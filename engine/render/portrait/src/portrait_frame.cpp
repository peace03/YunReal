// Pass order of the "Nobody" renderer (EddizEge/nobody, MIT): geometry, shadow atlas, UV light maps,
// visibility buffer, skin, eyes, then temporal AA, hair, depth of field, bloom and film.
#include "portrait_renderer_impl.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::portrait {

using rhi::Format;

namespace {

constexpr rhi::ClearColor kClear{.rgba = {0, 0, 0, 0}, .should_clear = true};
constexpr rhi::ClearColor kLoad{.rgba = {0, 0, 0, 0}, .should_clear = false};
constexpr u32 kEyeballVertices = 6912;
constexpr u32 kTearIndices = 6876, kMarginIndices = 10314, kCaruncleIndices = 26652;

} // namespace

void PortraitRendererImpl::reset_history() {
    clock_ = {};
    previous_equal_ = false;
    for (Eye& eye : eyes_) gpu_.upload(eye.previous, Mat4(0.0f));
}

Resource PortraitRendererImpl::seam(u32 size) const {
    return seams_[size == kLightMap ? 0 : size == kScatterMap ? 1 : 2];
}

void PortraitRendererImpl::uv_dispatch(rhi::IRhiCommandList& cmd, const ShaderPath& shader, u32 size, ResourceTable overrides) {
    overrides.emplace("seam_map", seam(size));
    gpu_.dispatch(cmd, shader, overrides, size / 8, size / 8);
}

Result<void> PortraitRendererImpl::record(rhi::IRhiCommandList& cmd, const PortraitView& view) {
    if (auto r = gpu_.status(); !r) return r;
    const bool cut = clock_.frame == 0;
    const bool moved = !geometry_ready_ || view.head_pose != last_view_.head_pose;
    const bool camera_still = !cut && view.eye == last_view_.eye && view.forward == last_view_.forward && view.tan_half_fov == last_view_.tan_half_fov;
    const bool lights_still = !cut && view.forward == last_view_.forward && view.head_pose == last_view_.head_pose;
    clock_.camera_age = camera_still ? clock_.camera_age + 1 : 0;
    clock_.light_age = lights_still ? clock_.light_age + 1 : 0;

    const f32 weight = eyelid_patch_weight(view, eye_centres_, desc_.width, desc_.height);
    patch_.blend = {weight, weight > 0.0f ? 1.0f : 0.0f, 0.0f, 0.0f};
    update_scene_constants(scene_data_, view, clock_, desc_.width, desc_.height);
    gpu_.upload(scene_constants_, scene_data_);
    gpu_.upload(patch_params_, patch_);
    gpu_.upload(head_matrix_, view.head_pose);
    gpu_.upload(motion_amount_, std::array<u32, 4>{});
    if (has_hair()) update_hair_constants(view, cut);

    update_geometry(cmd, moved);
    shadow_atlas(cmd);
    light_maps(cmd);
    visibility(cmd);
    if (has_hair()) lash_shadow(cmd);
    eyes(cmd);
    post(cmd);

    last_view_ = view;
    last_patch_ = weight;
    ++clock_.frame;
    return gpu_.status();
}

void PortraitRendererImpl::eyelid_patch(rhi::IRhiCommandList& cmd) {
    gpu_.dispatch(cmd, {"eyelid_patch", "spread"}, {}, 73);
    gpu_.dispatch(cmd, {"eyelid_patch", "patch_coarse_corners"}, {}, groups(patch_.counts[2], 64));
    if (patch_.blend[1] > 0.0f) {
        const u32 all = groups(patch_.counts[1], 64);
        const u32 x = std::min(1024u, all);
        gpu_.dispatch(cmd, {"eyelid_patch", "cs"}, {}, x, groups(all, x));
    }
}

void PortraitRendererImpl::update_geometry(rhi::IRhiCommandList& cmd, bool moved) {
    const auto keep_previous = [&] {
        gpu_.dispatch(cmd, {"corner_history", "cs"}, {}, groups(patch_.counts[0] + patch_.counts[1], 64));
    };
    if (!moved) {
        if (patch_.blend[0] != last_patch_) {
            eyelid_patch(cmd);
            previous_equal_ = false;
        }
        if (!previous_equal_) keep_previous();
        previous_equal_ = true;
        return;
    }
    const bool first = !geometry_ready_;
    if (!first) {
        if (patch_.blend[0] > 0.0f && last_patch_ <= 0.0f) eyelid_patch(cmd); // the patch has no previous frame yet
        if (!previous_equal_) keep_previous();
    }
    previous_equal_ = false;
    geometry_ready_ = true;
    gpu_.dispatch(cmd, {"deform_place", "cs"}, {}, groups(vertices_, 64));
    gpu_.dispatch(cmd, {"corner_split", "cs"}, {}, groups(vertices_, 64));
    eyelid_patch(cmd);
    if (first) keep_previous();

    const auto uv_raster = [&](std::string_view entry, rhi::TextureHandle a, rhi::TextureHandle b, Format format_a) {
        cmd.begin_render_pass({.color_targets = {a, b}, .clear_colors = {kClear, kClear}, .clear_depth = false, .width = kLightMap,
                               .height = kLightMap, .debug_name = "uv_raster." + std::string(entry)});
        if (gpu_.bind(cmd, {"uv_raster", entry}, "fs", {.colours = {format_a, Format::RGBA16_FLOAT}})) {
            cmd.set_index_buffer(triangles_);
            cmd.draw_indexed({.index_count = skin_triangles_ * 3});
        }
        cmd.end_render_pass();
    };
    uv_raster("vs", position_map_, normal_map_, Format::RGBA32_FLOAT);
    if (first) uv_raster("zone_vs", gpu_.table["zone_map"].texture, gpu_.table["zone_map_b"].texture, Format::RGBA16_FLOAT);
    refit_tree(cmd);
    if (first) uv_dispatch(cmd, {"uv_bridge", "cs"}, kScatterMap, {{"output_tex", gpu_.table["bridge_map"]}});
}

void PortraitRendererImpl::refit_tree(rhi::IRhiCommandList& cmd) {
    gpu_.dispatch(cmd, {"bvh_refit", "bvh_leaves"}, {}, groups(proxy_indices_, 64));
    for (usize i = tree_ranges_.size(); i-- > 0;) {
        gpu_.dispatch(cmd, {"bvh_refit", "bvh_boxes"}, {{"refit_range", tree_ranges_[i]}}, groups(tree_levels_[i + 1] - tree_levels_[i], 64));
    }
}

void PortraitRendererImpl::shadow_atlas(rhi::IRhiCommandList& cmd) {
    cmd.begin_render_pass({.depth_target = atlas_, .depth_clear_value = 1.0f, .width = 4 * kShadowTile, .height = 5 * kShadowTile,
                           .debug_name = "shadow_atlas"});
    if (gpu_.bind(cmd, {"shadow_atlas", "vs"}, "empty_fs", {.depth = Format::D16_UNORM, .depth_compare = rhi::CompareOp::Less})) {
        cmd.set_index_buffer(proxy_);
        for (u32 i = 0; i < 32; ++i) {
            const AtlasTile tile = shadow_atlas_tile(i);
            cmd.set_viewport_rect(tile.x, tile.y, tile.size, tile.size);
            cmd.draw_indexed({.index_count = proxy_indices_, .first_instance = i});
        }
    }
    cmd.end_render_pass();
}

/// Separable blur along the skin in millimetres; `sigma` indexes the four kernel widths.
void PortraitRendererImpl::blur(rhi::IRhiCommandList& cmd, u32 sigma, Resource input, Resource scratch, Resource output, u32 size, u32 output_size) {
    static constexpr std::array<const char*, 4> kSigmaMm{"0.5", "0.866", "1.732", "3.464"};
    const auto shader = [&](const char* vertical) {
        return ShaderPath{"uv_blur", "cs", {std::string("YR_BLUR_SIGMA_MM=") + kSigmaMm[sigma], std::string("YR_BLUR_VERTICAL=") + vertical}};
    };
    uv_dispatch(cmd, shader("0"), size, {{"input_tex", input}, {"output_tex", scratch}});
    uv_dispatch(cmd, shader("1"), output_size, {{"input_tex", scratch}, {"output_tex", output}});
}

void PortraitRendererImpl::light_maps(rhi::IRhiCommandList& cmd) {
    const u32 read = clock_.uv_age & 1u;
    const u32 write = 1u - read;
    const Resource visibility_now{light_layers_, 0, write * 3}, transmit_now{light_layers_, 0, write * 3 + 1};
    const Resource transmit_old{light_layers_, 0, read * 3 + 1};
    uv_dispatch(cmd, {"ear_visibility", "cs"}, kLightMap,
                {{"visibility_history", {light_layers_, 0, read * 3}}, {"transmit_history", transmit_old},
                 {"output_visibility", visibility_now}, {"output_transmit", transmit_now}});
    gpu_.table["light_visibility_map"] = visibility_now;
    gpu_.table["transmitted_map"] = transmit_now;
    gpu_.table["uv_light_layers"] = {light_layers_, 0, write * 2, 3};
    gpu_.table["uv_layer_index"] = uv_layers_[write];

    // Once history is long enough, the bounce and the scattering take turns (every other frame each).
    const bool alternate = scene_data_.still_frames != std::floor(scene_data_.still_frames);
    const bool bounce_turn = !alternate || read == 1u;
    if (bounce_turn) {
        const u32 q = bounce_index_++ & 1u;
        uv_dispatch(cmd, {"bounce_trace", "cs"}, kScatterMap, {});
        uv_dispatch(cmd, {"bounce_gather", "cs"}, kScatterMap, {{"bounce_history", bounce_[q]}, {"output_bounce", bounce_[1 - q]}});
        gpu_.table["bounce_map"] = bounce_[1 - q];
    }
    ++clock_.uv_age;
    if (alternate && bounce_turn) return;

    const rhi::TextureHandle idle_bounce = bounce_[bounce_index_ & 1u ? 0 : 1];
    const Resource half_mm{light_layers_, 0, 2};
    const auto scatter = [&](u32 layer) { return Resource{scatter_, 0, layer}; };
    gpu_.table["scatter_1mm_map"] = scatter(0);
    uv_dispatch(cmd, {"uv_shading", "cs"}, kLightMap, {{"output_tex", irradiance_}, {"uv_task", uv_tasks_[0]}});
    blur(cmd, 0, irradiance_, transmit_old, half_mm, kLightMap, kLightMap);
    blur(cmd, 1, half_mm, idle_bounce, scatter(0), kScatterMap, kScatterMap);
    blur(cmd, 2, scatter(0), idle_bounce, scatter(1), kScatterMap, kScatterMap);
    blur(cmd, 3, scatter(1), blur_scratch_, scatter(2), kScatterMap / 2, kScatterMap);
    uv_dispatch(cmd, {"uv_shading", "cs"}, kScatterMap, {{"output_tex", outgoing_}, {"uv_task", uv_tasks_[1]}});
}

/// Triangle number and depth of the skin; the eye balls hide it and write their own depth only with `eye_depth`.
void PortraitRendererImpl::visibility_ids(rhi::IRhiCommandList& cmd, rhi::BufferHandle scene, bool eye_depth, std::string_view name) {
    const ResourceTable constants{{"S", scene}};
    cmd.begin_render_pass({.color_targets = {visibility_}, .clear_colors = {kClear}, .depth_target = depth_, .depth_clear_value = 0.0f,
                           .width = desc_.width, .height = desc_.height, .debug_name = std::string(name)});
    RasterState state{.colours = {Format::R32_UINT}, .depth = Format::D32_FLOAT};
    if (gpu_.bind(cmd, {"visibility", "triangle_id_vs"}, "triangle_id_fs", state, constants)) {
        cmd.draw({.vertex_count = skin_triangles_ * 3});
        if (patch_.blend[1] > 0.0f) cmd.draw({.vertex_count = patch_triangles_ * 3, .first_vertex = (skin_triangles_ + eye_triangles_) * 3});
    }
    state.depth_write = eye_depth;
    if (gpu_.bind(cmd, {"visibility", "eye_depth_vs"}, "eye_id_fs", state, constants)) {
        cmd.draw({.vertex_count = eye_triangles_ * 3, .first_vertex = skin_triangles_ * 3});
    }
    cmd.end_render_pass();
}

void PortraitRendererImpl::visibility(rhi::IRhiCommandList& cmd) {
    const u32 w = desc_.width, h = desc_.height;
    visibility_ids(cmd, scene_constants_, false, "visibility");
    cmd.begin_render_pass({.color_targets = {scene_, motion_}, .clear_colors = {kClear, kClear}, .clear_depth = false, .width = w, .height = h,
                           .debug_name = "skin"});
    if (gpu_.bind(cmd, {"skin", "fullscreen_vs"}, "skin_fs", {.colours = {Format::RGBA16_FLOAT, Format::RG16_FLOAT}})) cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
}

void PortraitRendererImpl::eyes(rhi::IRhiCommandList& cmd) {
    for (const Eye& eye : eyes_) {
        gpu_.dispatch(cmd, {"eye_prepare", "cs"}, {{"eye_frame", eye.frame}, {"eye_data_rw", eye.data}, {"eye_previous", eye.previous}}, 1);
    }
    cmd.begin_render_pass({.color_targets = {scene_, motion_}, .clear_colors = {kLoad, kLoad}, .depth_target = depth_, .clear_depth = false,
                           .width = desc_.width, .height = desc_.height, .debug_name = "eyes"});
    const RasterState ball{.colours = {Format::RGBA16_FLOAT, Format::RG16_FLOAT}, .depth = Format::D32_FLOAT};
    RasterState film = ball;
    film.blend = true;
    film.equation = rhi::BlendEquation::Premultiplied;
    film.write_masks = {rhi::kColorWriteAll, 0};
    film.vertex_stride = 52;
    film.attributes = {{"POSITION", Format::RGB32_FLOAT, 0}, {"NORMAL", Format::RGB32_FLOAT, 12}, {"PARAMS", Format::RGBA32_FLOAT, 24},
                       {"PREVIOUS", Format::RGB32_FLOAT, 40}};
    const auto mesh = [&](const Eye& eye, std::string_view vs, std::string_view fs, bool depth_write, u32 first, u32 count) {
        film.depth_write = depth_write;
        if (!gpu_.bind(cmd, {"eye", vs}, fs, film, {{"eye_data", eye.data}, {"lash_occlusion_tex", eye.lash}})) return;
        cmd.set_vertex_buffer(0, eye_vertices_);
        cmd.set_index_buffer(eye_indices_);
        cmd.draw_indexed({.index_count = count, .first_index = eye.first_index + first});
    };
    for (const Eye& eye : eyes_) {
        if (gpu_.bind(cmd, {"eye", "eyeball_vs"}, "eyeball_fs", ball, {{"eye_data", eye.data}, {"lash_occlusion_tex", eye.lash}})) {
            cmd.draw({.vertex_count = kEyeballVertices});
        }
        mesh(eye, "lid_mesh_vs", "caruncle_fs", true, kTearIndices + kMarginIndices, kCaruncleIndices);
        mesh(eye, "lid_margin_vs", "lid_margin_fs", false, kTearIndices, kMarginIndices);
    }
    for (const Eye& eye : eyes_) mesh(eye, "lid_mesh_vs", "tear_fs", false, 0, kTearIndices);
    cmd.end_render_pass();
}

void PortraitRendererImpl::post(rhi::IRhiCommandList& cmd) {
    const u32 w = desc_.width, h = desc_.height;
    const auto old_history = history_[clock_.frame & 1u];
    auto sharp = history_[1u - (clock_.frame & 1u)];
    gpu_.dispatch(cmd, {"temporal_aa", "cs"}, {{"scene_tex", scene_}, {"history_tex", old_history}, {"output_tex", sharp}}, groups(w, 8), groups(h, 8));
    if (has_hair()) sharp = hair(cmd, sharp);
    gpu_.dispatch(cmd, {"focus_tiles", "focus_gather"}, {{"scene_tex", sharp}, {"tile_tex", focus_tiles_[1]}, {"output_tex", focus_tiles_[0]}},
                  groups(w, 128), groups(h, 128));
    gpu_.dispatch(cmd, {"focus_tiles", "spread"}, {{"scene_tex", sharp}, {"tile_tex", focus_tiles_[0]}, {"output_tex", focus_tiles_[1]}},
                  groups(w, 128), groups(h, 128));
    gpu_.dispatch(cmd, {"depth_of_field", "cs"}, {{"scene_tex", sharp}, {"focus_tiles_tex", focus_tiles_[1]}, {"output_tex", focused_}},
                  groups(w, 8), groups(h, 8));
    const auto level = [&](std::string_view entry, u32 i, rhi::TextureHandle input, rhi::TextureHandle upper, rhi::TextureHandle output) {
        gpu_.dispatch(cmd, {"bloom", entry}, {{"input_tex", input}, {"upper_tex", upper}, {"output_tex", output}}, groups(w >> (i + 1), 8),
                      groups(h >> (i + 1), 8));
    };
    for (u32 i = 0; i < kBloomLevels; ++i) level("bloom_down", i, i == 0 ? focused_ : bloom_down_[i - 1], focused_, bloom_down_[i]);
    for (u32 i = kBloomLevels; i-- > 0;) level("bloom_up", i, i + 1 == kBloomLevels ? bloom_down_[i] : bloom_up_[i + 1], bloom_down_[i], bloom_up_[i]);
    gpu_.dispatch(cmd, {"camera_film", "cs"}, {{"scene_tex", focused_}, {"bloom_tex", bloom_up_[0]}, {"output_tex", result_}}, groups(w, 8), groups(h, 8));
}

} // namespace yr::render::portrait
