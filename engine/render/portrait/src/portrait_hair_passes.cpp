// Compute hair of "Nobody" (EddizEge/nobody, MIT; src/kil/kil.wgsl): no triangles. Strands are lit, cut into 16-pixel
// slices and written into three nearest layers plus a coverage sum per pixel; only touched 8x8 tiles are resolved.
#include "portrait_renderer_impl.hpp"

namespace yr::render::portrait {

using rhi::Format;

namespace {

constexpr rhi::ClearColor kLoad{.rgba = {0, 0, 0, 0}, .should_clear = false};
constexpr u32 kLashVertices = 36;    ///< six quads per lash
constexpr f32 kEyeRadius = 0.0116f;
constexpr f32 kFuzzPixelMm = 0.21f;  ///< farther away the skin shader's fuzz term stands in
// Byte offsets in the indirect argument buffer written by hair.slang.
constexpr u64 kThinArgs = 0, kTileArgs = 16, kDrawArgs = 32, kWideArgs = 48;

} // namespace

void PortraitRendererImpl::create_hair(const PortraitPackage& package) {
    auto loaded = load_hair(package, skin_triangles_);
    if (!loaded) return gpu_.fail(loaded.error());
    hair_ = std::move(*loaded);
    const u32 w = desc_.width, h = desc_.height;
    hair_tile_count_ = groups(w, 8) * groups(h, 8);
    const u64 points = hair_.point_count, strands = hair_.strand_count;
    const auto shared = [&](std::string_view name, u64 bytes) {
        const auto b = gpu_.buffer(name, bytes, BufferUse::Storage);
        gpu_.table[std::string(name)] = gpu_.table[std::string(name) + "_rw"] = b;
        return b;
    };
    auto& t = gpu_.table;
    t["strands"] = gpu_.buffer("strands", hair_.strands);
    t["point_strand"] = gpu_.buffer("point_strand", hair_.point_strand);
    t["segments"] = gpu_.buffer("strand_segments", hair_.segments);
    t["fuzz_table"] = gpu_.buffer("fuzz_table", hair_.fuzz);
    t["root_positions"] = gpu_.buffer("root_positions", u64{vertices_} * 12, BufferUse::Storage);
    t["root_normals"] = gpu_.buffer("root_normals", u64{vertices_} * 12, BufferUse::Storage);
    // Every point twice (hair, contact shade), the root ends under the skin, the fuzz.
    shared("points", (2 * points + 2 * strands + 3 * kMaxFuzz) * 12);
    shared("point_colours", (points + 3 * kMaxFuzz) * 8);
    shared("strand_state", strands * 16);
    shared("slices", u64{kMaxSlices} * 8);
    shared("hair_tiles", u64{hair_tile_count_} * 4);
    t["hair_layers"] = gpu_.buffer("hair_layers", (u64{w} * h * 6 + hair_tile_count_) * 4, BufferUse::Storage);
    t["hair_counters"] = hair_counters_ = gpu_.buffer("hair_counters", 16, BufferUse::Storage);
    t["hair_arguments"] = t["hair_arguments_rw"] = hair_arguments_ = gpu_.buffer("hair_arguments", 64, BufferUse::Indirect);
    t["hair_frame"] = hair_frame_ = gpu_.uniform("hair_frame", HairFrame{});
    t["hair_counts"] = gpu_.uniform("hair_counts", std::array<u32, 4>{hair_.strand_count, hair_.segment_count, hair_.point_count, vertices_});
    lash_range_ = gpu_.uniform("lash_range", std::array<u32, 4>{hair_.first_lash, hair_.lash_count, 0, 0});
    scene_still_ = gpu_.uniform("scene_still", scene_data_);
    t["head_matrix_previous"] = head_previous_ = gpu_.uniform("head_matrix_previous", Mat4(1.0f));
    t["eye_places"] = eye_places_ = gpu_.uniform("eye_places", std::array<Vec4, 4>{});
    t["fine_gain"] = gpu_.uniform("fine_gain", Vec4(0.0f)); // only other ages sharpen
    hair_.strands = hair_.point_strand = hair_.segments = hair_.fuzz = {}; // on the GPU now

    t["hair_output"] = t["hair_colour_tex"] = screen("hair_colour", w, h, Format::RGBA16_FLOAT, false);
    t["hair_depth"] = t["hair_depth_rw"] = screen("hair_depth", w, h, Format::R32_UINT, false);
    for (auto& history : hair_history_) {
        const rhi::TextureDesc desc{.width = w, .height = h, .format = Format::RGBA16_FLOAT, .uav = true, .debug_name = "portrait_hair_history"};
        history = gpu_.texture(desc);
        gpu_.clear(desc, history);
    }
    // Chiang et al. 2016 lobes: azimuth x tilt x angle table and its albedo, both only depend on constants.
    t["lobe_table"] = t["lobe_table_rw"] = gpu_.texture({.width = 64, .height = 32, .depth = 32, .format = Format::RGBA16_FLOAT, .uav = true,
                                                         .debug_name = "portrait_lobe_table"});
    t["albedo_table"] = t["albedo_table_rw"] = screen("albedo_table", 32, 32, Format::RGBA16_FLOAT, false);
    gpu_.run([&](rhi::IRhiCommandList& cmd) {
        gpu_.dispatch(cmd, {"hair", "build_lobe_table"}, {}, 16, 8, 8);
        gpu_.dispatch(cmd, {"hair", "build_albedo_table"}, {}, 4, 4);
    });
}

void PortraitRendererImpl::update_hair_constants(const PortraitView& view, bool cut) {
    SceneConstants still = scene_data_;
    still.view_projection = unjittered_view_projection(view, desc_.width, desc_.height);
    gpu_.upload(scene_still_, still);
    const HairFrame frame = hair_frame_constants(still, hair_, view.head_pose);
    fuzz_visible_ = hair_pixel_mm(frame) <= kFuzzPixelMm;
    gpu_.upload(hair_frame_, frame);
    gpu_.upload(hair_counters_, std::array<u32, 4>{});
    gpu_.upload(head_previous_, cut ? view.head_pose : last_view_.head_pose);
    std::array<Vec4, 4> places{};
    for (usize i = 0; i < 2; ++i) {
        places[2 * i] = Vec4(Vec3(view.head_pose * Vec4(eye_centres_[i], 1.0f)), kEyeRadius);
        places[2 * i + 1] = Vec4(Vec3(view.head_pose[2]), 0.0f);
    }
    gpu_.upload(eye_places_, places);
}

/// Adds the lashes to the shadow atlas: they shade the eyes, drawn next, and the hair roots. The skin has its own baked
/// hair shade (hair_shadow_tex).
void PortraitRendererImpl::lash_shadow(rhi::IRhiCommandList& cmd) {
    cmd.begin_render_pass({.depth_target = atlas_, .clear_depth = false, .width = 4 * kShadowTile, .height = 5 * kShadowTile,
                           .debug_name = "hair_lash_shadow"});
    if (gpu_.bind(cmd, {"lash_shadow", "vs"}, "empty_fs", {.depth = Format::D16_UNORM, .depth_compare = rhi::CompareOp::Less},
                  {{"hair_counts", lash_range_}})) {
        cmd.draw({.vertex_count = kLashVertices, .instance_count = 32 * hair_.lash_count});
    }
    cmd.end_render_pass();
}

/// Draws the strands over the anti-aliased picture `bare` and returns the filtered result.
rhi::TextureHandle PortraitRendererImpl::hair(rhi::IRhiCommandList& cmd, rhi::TextureHandle bare) {
    cmd.copy_texture(scene_, bare);
    visibility_ids(cmd, scene_still_, true, "hair_visibility"); // strands need the depth of the unjittered camera
    const ResourceTable in{{"S", scene_still_}, {"scene_tex", scene_}};
    gpu_.dispatch(cmd, {"hair_prepare", "copy_roots"}, in, groups(vertices_, 64));
    gpu_.dispatch(cmd, {"hair", "transform_strands"}, in, groups(hair_.strand_count, 64));
    if (fuzz_visible_) gpu_.dispatch(cmd, {"hair", "grow_fuzz"}, in, groups(skin_triangles_, 64));
    gpu_.dispatch(cmd, {"hair", "write_dispatch_arguments"}, in, 1);
    gpu_.dispatch_indirect(cmd, {"hair", "raster_thin"}, in, hair_arguments_, kThinArgs);
    gpu_.dispatch_indirect(cmd, {"hair", "raster_wide"}, in, hair_arguments_, kWideArgs);
    gpu_.dispatch(cmd, {"hair", "list_tiles"}, in, groups(hair_tile_count_, 64));
    gpu_.dispatch(cmd, {"hair", "write_tile_arguments"}, in, 1);
    gpu_.dispatch_indirect(cmd, {"hair", "resolve_tiles"}, in, hair_arguments_, kTileArgs);
    gpu_.dispatch_indirect(cmd, {"hair", "resolve_tiles_near"}, in, hair_arguments_, kTileArgs);

    cmd.begin_render_pass({.color_targets = {scene_}, .clear_colors = {kLoad}, .depth_target = depth_, .clear_depth = false,
                           .width = desc_.width, .height = desc_.height, .debug_name = "hair_blend"});
    if (gpu_.bind(cmd, {"hair_blend", "vs"}, "fs", {.colours = {Format::RGBA16_FLOAT}, .depth = Format::D32_FLOAT,
                                                   .depth_compare = rhi::CompareOp::Always})) {
        cmd.draw_indirect(hair_arguments_, kDrawArgs);
    }
    cmd.end_render_pass();

    const auto old_history = hair_history_[clock_.frame & 1u], result = hair_history_[1u - (clock_.frame & 1u)];
    gpu_.dispatch(cmd, {"hair_temporal", "cs"}, {{"scene_tex", scene_}, {"bare_tex", bare}, {"history_tex", old_history}, {"output_tex", result}},
                  groups(desc_.width, 8), groups(desc_.height, 8));
    return result;
}

} // namespace yr::render::portrait
