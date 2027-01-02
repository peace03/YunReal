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
    return pool_->seams[size == kLightMap ? 0 : size == kScatterMap ? 1 : 2];
}

void PortraitRendererImpl::uv_dispatch(rhi::IRhiCommandList& cmd, const ShaderPath& shader, u32 size, ResourceTable overrides) {
    overrides.emplace("seam_map", seam(size));
    gpu_.dispatch(cmd, shader, overrides, size / 8, size / 8);
}

Result<void> PortraitRendererImpl::record(rhi::IRhiCommandList& cmd, const PortraitView& view) {
    if (auto r = gpu_.status(); !r) return r;
    if (!pool_->claim(this)) { // the work buffers and the picture's history hold somebody else
        const u32 light_history = clock_.uv_age;
        reset_history();
        clock_.uv_age = light_history;
        geometry_ready_ = zones_drawn_ = points_listed_ = false;
    }
    const bool cut = clock_.frame == 0;
    const bool mouth_moved = view.mouth_open != mouth_open_;
    if (mouth_moved) set_mouth(view.mouth_open);
    const bool moved = !geometry_ready_ || mouth_moved || view.head_pose != last_view_.head_pose;
    const bool camera_still = !cut && view.eye == last_view_.eye && view.forward == last_view_.forward && view.tan_half_fov == last_view_.tan_half_fov;
    const bool lights_still = !cut && view.forward == last_view_.forward && view.head_pose == last_view_.head_pose;
    clock_.camera_age = camera_still ? clock_.camera_age + 1 : 0;
    clock_.light_age = lights_still ? clock_.light_age + 1 : 0;

    const f32 weight = eyelid_patch_weight(view, eye_centres_, pool_->desc.width, pool_->desc.height);
    patch_.blend = {weight, weight > 0.0f ? 1.0f : 0.0f, 0.0f, 0.0f};
    update_scene_constants(scene_data_, view, clock_, pool_->desc.width, pool_->desc.height);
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
    if (view.matte) matte(cmd);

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
            cmd.set_index_buffer(pool_->triangles);
            cmd.draw_indexed({.index_count = skin_triangles_ * 3});
        }
        cmd.end_render_pass();
    };
    uv_raster("vs", pool_->position_map, pool_->normal_map, Format::RGBA32_FLOAT);
    if (!zones_drawn_) uv_raster("zone_vs", pool_->gpu.table["zone_map"].texture, pool_->gpu.table["zone_map_b"].texture, Format::RGBA16_FLOAT);
    zones_drawn_ = true;
    refit_tree(cmd);
    if (first) uv_dispatch(cmd, {"uv_bridge", "cs"}, kScatterMap, {{"output_tex", pool_->bridge}});
}

void PortraitRendererImpl::refit_tree(rhi::IRhiCommandList& cmd) {
    gpu_.dispatch(cmd, {"bvh_refit", "bvh_leaves"}, {}, groups(proxy_indices_, 64));
    for (usize i = tree_ranges_.size(); i-- > 0;) {
        gpu_.dispatch(cmd, {"bvh_refit", "bvh_boxes"}, {{"refit_range", tree_ranges_[i]}}, groups(tree_levels_[i + 1] - tree_levels_[i], 64));
    }
}

void PortraitRendererImpl::shadow_atlas(rhi::IRhiCommandList& cmd) {
    cmd.begin_render_pass({.depth_target = pool_->atlas, .depth_clear_value = 1.0f, .width = 4 * kShadowTile, .height = 5 * kShadowTile,
                           .debug_name = "shadow_atlas"});
    if (gpu_.bind(cmd, {"shadow_atlas", "vs"}, "empty_fs", {.depth = Format::D16_UNORM, .depth_compare = rhi::CompareOp::Less})) {
        cmd.set_index_buffer(pool_->proxy);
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

void PortraitRendererImpl::copy_layer(rhi::IRhiCommandList& cmd, Resource from, Resource to, u32 size) {
    gpu_.dispatch(cmd, {"map_transfer", "copy_layer"}, {{"input_tex", from}, {"output_tex", to}}, size / 8, size / 8);
}

void PortraitRendererImpl::light_maps(rhi::IRhiCommandList& cmd) {
    // The pool's spare takes this frame's maps and becomes the person's; last frame's become the spare.
    gpu_.trade(light_layers_, pool_->gpu, pool_->spare_light);
    const auto now = [&](u32 layer) { return Resource{light_layers_, 0, layer}; };
    const auto old = [&](u32 layer) { return Resource{pool_->spare_light, 0, layer}; };
    uv_dispatch(cmd, {"ear_visibility", "cs"}, kLightMap,
                {{"visibility_history", old(0)}, {"transmit_history", old(1)}, {"output_visibility", now(0)}, {"output_transmit", now(1)}});
    gpu_.table["light_visibility_map"] = now(0);
    gpu_.table["transmitted_map"] = now(1);
    gpu_.table["uv_light_layers"] = {light_layers_, 0, 0, kLightLayers};

    // Once history is long enough, the bounce and the scattering take turns (every other frame each).
    const bool alternate = scene_data_.still_frames != std::floor(scene_data_.still_frames);
    const bool bounce_turn = !alternate || (clock_.uv_age & 1u) != 0;
    if (bounce_turn) {
        gpu_.trade(bounce_, pool_->gpu, pool_->spare_bounce);
        uv_dispatch(cmd, {"bounce_trace", "cs"}, kScatterMap, {});
        uv_dispatch(cmd, {"bounce_gather", "cs"}, kScatterMap, {{"bounce_history", pool_->spare_bounce}, {"output_bounce", bounce_}});
    }
    gpu_.table["bounce_map"] = bounce_;
    ++clock_.uv_age;
    if (alternate && bounce_turn) return copy_layer(cmd, old(2), now(2), kLightMap);

    const rhi::TextureHandle idle_bounce = pool_->spare_bounce;
    const auto scatter = [&](u32 layer) { return Resource{scatter_, 0, layer}; };
    gpu_.table["scatter_1mm_map"] = scatter(0);
    uv_dispatch(cmd, {"uv_shading", "cs"}, kLightMap, {{"output_tex", pool_->irradiance}, {"uv_task", uv_tasks_[0]}});
    blur(cmd, 0, pool_->irradiance, old(1), now(2), kLightMap, kLightMap);
    blur(cmd, 1, now(2), idle_bounce, scatter(0), kScatterMap, kScatterMap);
    blur(cmd, 2, scatter(0), idle_bounce, scatter(1), kScatterMap, kScatterMap);
    blur(cmd, 3, scatter(1), pool_->blur_scratch, scatter(2), kScatterMap / 2, kScatterMap);
    uv_dispatch(cmd, {"uv_shading", "cs"}, kScatterMap, {{"output_tex", outgoing_}, {"uv_task", uv_tasks_[1]}});
}

/// Triangle number and depth of the skin; the eye balls hide it and write their own depth only with `eye_depth`.
void PortraitRendererImpl::visibility_ids(rhi::IRhiCommandList& cmd, rhi::BufferHandle scene, bool eye_depth, std::string_view name) {
    const ResourceTable constants{{"S", scene}};
    cmd.begin_render_pass({.color_targets = {pool_->visibility}, .clear_colors = {kClear}, .depth_target = pool_->depth, .depth_clear_value = 0.0f,
                           .width = pool_->desc.width, .height = pool_->desc.height, .debug_name = std::string(name)});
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
    const u32 w = pool_->desc.width, h = pool_->desc.height;
    visibility_ids(cmd, scene_constants_, false, "visibility");
    const bool half = scene_data_.checkerboard > 0.5f;
    if (half && !half_scene_.is_valid()) {
        half_scene_ = gpu_.texture({.width = (w + 1) / 2, .height = h, .format = Format::RGBA16_FLOAT, .render_target = true, .debug_name = "portrait_half_scene"});
        half_motion_ = gpu_.texture({.width = (w + 1) / 2, .height = h, .format = Format::RG16_FLOAT, .render_target = true, .debug_name = "portrait_half_motion"});
    }
    const RasterState colour_and_motion{.colours = {Format::RGBA16_FLOAT, Format::RG16_FLOAT}};
    cmd.begin_render_pass({.color_targets = {half ? half_scene_ : pool_->scene, half ? half_motion_ : pool_->motion}, .clear_colors = {kClear, kClear},
                           .clear_depth = false, .width = half ? (w + 1) / 2 : w, .height = h, .debug_name = "skin"});
    if (gpu_.bind(cmd, {"skin", "fullscreen_vs"}, "skin_fs", colour_and_motion)) cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
    if (!half) return;
    cmd.begin_render_pass({.color_targets = {pool_->scene, pool_->motion}, .clear_colors = {kClear, kClear}, .clear_depth = false, .width = w, .height = h,
                           .debug_name = "skin_fill"});
    const ResourceTable in{{"half_scene", half_scene_}, {"half_motion", half_motion_}, {"checker_depth", pool_->depth}};
    const char* fill = scene_data_.checkerboard < 1.5f ? "fill_odd_fs" : "fill_even_fs";
    if (gpu_.bind(cmd, {"yr_checker", "full_vs"}, fill, colour_and_motion, in)) cmd.draw({.vertex_count = 3});
    cmd.end_render_pass();
}

void PortraitRendererImpl::eyes(rhi::IRhiCommandList& cmd) {
    for (const Eye& eye : eyes_) {
        gpu_.dispatch(cmd, {"eye_prepare", "cs"}, {{"eye_frame", eye.frame}, {"eye_data_rw", eye.data}, {"eye_previous", eye.previous}}, 1);
    }
    cmd.begin_render_pass({.color_targets = {pool_->scene, pool_->motion}, .clear_colors = {kLoad, kLoad}, .depth_target = pool_->depth, .clear_depth = false,
                           .width = pool_->desc.width, .height = pool_->desc.height, .debug_name = "eyes"});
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
        cmd.set_index_buffer(pool_->eye_indices);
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
    draw_extra(cmd);
    cmd.end_render_pass();
}

void PortraitRendererImpl::post(rhi::IRhiCommandList& cmd) {
    const u32 w = pool_->desc.width, h = pool_->desc.height;
    const auto old_history = pool_->history[clock_.frame & 1u];
    auto sharp = pool_->history[1u - (clock_.frame & 1u)];
    gpu_.dispatch(cmd, {"temporal_aa", "cs"}, {{"scene_tex", pool_->scene}, {"history_tex", old_history}, {"output_tex", sharp}}, groups(w, 8), groups(h, 8));
    if (has_hair()) sharp = hair(cmd, sharp);
    gpu_.dispatch(cmd, {"focus_tiles", "focus_gather"}, {{"scene_tex", sharp}, {"tile_tex", pool_->focus_tiles[1]}, {"output_tex", pool_->focus_tiles[0]}},
                  groups(w, 128), groups(h, 128));
    gpu_.dispatch(cmd, {"focus_tiles", "spread"}, {{"scene_tex", sharp}, {"tile_tex", pool_->focus_tiles[0]}, {"output_tex", pool_->focus_tiles[1]}},
                  groups(w, 128), groups(h, 128));
    gpu_.dispatch(cmd, {"depth_of_field", "cs"}, {{"scene_tex", sharp}, {"focus_tiles_tex", pool_->focus_tiles[1]}, {"output_tex", pool_->focused}},
                  groups(w, 8), groups(h, 8));
    const auto level = [&](std::string_view entry, u32 i, rhi::TextureHandle input, rhi::TextureHandle upper, rhi::TextureHandle output) {
        gpu_.dispatch(cmd, {"bloom", entry}, {{"input_tex", input}, {"upper_tex", upper}, {"output_tex", output}}, groups(w >> (i + 1), 8),
                      groups(h >> (i + 1), 8));
    };
    for (u32 i = 0; i < kBloomLevels; ++i) level("bloom_down", i, i == 0 ? pool_->focused : pool_->bloom_down[i - 1], pool_->focused, pool_->bloom_down[i]);
    for (u32 i = kBloomLevels; i-- > 0;) level("bloom_up", i, i + 1 == kBloomLevels ? pool_->bloom_down[i] : pool_->bloom_up[i + 1], pool_->bloom_down[i], pool_->bloom_up[i]);
    gpu_.dispatch(cmd, {"camera_film", "cs"}, {{"scene_tex", pool_->focused}, {"bloom_tex", pool_->bloom_up[0]}, {"output_tex", pool_->result}}, groups(w, 8), groups(h, 8));
}

} // namespace yr::render::portrait
