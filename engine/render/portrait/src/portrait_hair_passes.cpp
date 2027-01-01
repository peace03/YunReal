// Compute hair of "Nobody" (EddizEge/nobody, MIT; src/kil/kil.wgsl): no triangles. Strands are lit, cut into 16-pixel
// slices and written into three nearest layers plus a coverage sum per pixel; only touched 8x8 tiles are resolved.
#include "portrait_bake.hpp"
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
    pool_->share_hair(vertices_, hair_.strand_count, hair_.point_count, hair_.segment_count);
    auto& t = gpu_.table;
    t["strands"] = gpu_.buffer("strands", hair_.strands);
    t["fuzz_table"] = gpu_.buffer("fuzz_table", hair_.fuzz);
    t["hair_frame"] = hair_frame_ = gpu_.uniform("hair_frame", HairFrame{});
    t["hair_counts"] = gpu_.uniform("hair_counts", std::array<u32, 4>{hair_.strand_count, hair_.segment_count, hair_.point_count, vertices_});
    lash_range_ = gpu_.uniform("lash_range", std::array<u32, 4>{hair_.first_lash, hair_.lash_count, 0, 0});
    scene_still_ = gpu_.uniform("scene_still", scene_data_);
    t["head_matrix_previous"] = head_previous_ = gpu_.uniform("head_matrix_previous", Mat4(1.0f));
    t["eye_places"] = eye_places_ = gpu_.uniform("eye_places", std::array<Vec4, 4>{});
    t["fine_gain"] = gpu_.uniform("fine_gain", Vec4(0.0f)); // only other ages sharpen
    if (hair_.long_hair[1] != 0) {
        t["long_hair"] = gpu_.uniform("long_hair", hair_.long_hair);
        t["hair_guides"] = gpu_.buffer("hair_guides", hair_.guides);
        t["hair_veil_tex"] = compressed_entry(gpu_, package, "hair_veil", Format::BC7_UNORM);
        t["hair_veil_head"] = head_matrix_;
        for (const char* module : {"skin", "uv_shading"}) gpu_.define(module, "YR_LONG_HAIR");
    }
    hair_.strands = hair_.fuzz = hair_.guides = {}; // on the GPU now
}

void PortraitRendererImpl::update_hair_constants(const PortraitView& view, bool cut) {
    SceneConstants still = scene_data_;
    still.view_projection = unjittered_view_projection(view, pool_->desc.width, pool_->desc.height);
    gpu_.upload(scene_still_, still);
    const HairFrame frame = hair_frame_constants(still, hair_, view.head_pose);
    fuzz_visible_ = hair_pixel_mm(frame) <= kFuzzPixelMm;
    gpu_.upload(hair_frame_, frame);
    gpu_.upload(pool_->hair_counters, std::array<u32, 4>{});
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
    cmd.begin_render_pass({.depth_target = pool_->atlas, .clear_depth = false, .width = 4 * kShadowTile, .height = 5 * kShadowTile,
                           .debug_name = "hair_lash_shadow"});
    if (gpu_.bind(cmd, {"lash_shadow", "vs"}, "empty_fs", {.depth = Format::D16_UNORM, .depth_compare = rhi::CompareOp::Less},
                  {{"hair_counts", lash_range_}})) {
        cmd.draw({.vertex_count = kLashVertices, .instance_count = 32 * hair_.lash_count});
    }
    cmd.end_render_pass();
}

/// Draws the strands over the anti-aliased picture `bare` and returns the filtered result.
rhi::TextureHandle PortraitRendererImpl::hair(rhi::IRhiCommandList& cmd, rhi::TextureHandle bare) {
    cmd.copy_texture(pool_->scene, bare);
    visibility_ids(cmd, scene_still_, true, "hair_visibility"); // strands need the depth of the unjittered camera
    const ResourceTable in{{"S", scene_still_}, {"scene_tex", pool_->scene}};
    if (!points_listed_) gpu_.dispatch(cmd, {"hair_prepare", "list_points"}, in, groups(hair_.strand_count, 64));
    points_listed_ = true;
    gpu_.dispatch(cmd, {"hair_prepare", "copy_roots"}, in, groups(vertices_, 64));
    gpu_.dispatch(cmd, {"hair", "transform_strands"}, in, groups(hair_.strand_count, 64));
    if (hair_.long_hair[1] != 0) gpu_.dispatch(cmd, {"long_hair", "transform_long_strands"}, in, groups(hair_.long_hair[1], 64));
    if (fuzz_visible_) gpu_.dispatch(cmd, {"hair", "grow_fuzz"}, in, groups(skin_triangles_, 64));
    gpu_.dispatch(cmd, {"hair", "write_dispatch_arguments"}, in, 1);
    gpu_.dispatch_indirect(cmd, {"hair", "raster_thin"}, in, pool_->hair_arguments, kThinArgs);
    gpu_.dispatch_indirect(cmd, {"hair", "raster_wide"}, in, pool_->hair_arguments, kWideArgs);
    gpu_.dispatch(cmd, {"hair", "list_tiles"}, in, groups(pool_->hair_tiles, 64));
    gpu_.dispatch(cmd, {"hair", "write_tile_arguments"}, in, 1);
    gpu_.dispatch_indirect(cmd, {"hair", "resolve_tiles"}, in, pool_->hair_arguments, kTileArgs);
    gpu_.dispatch_indirect(cmd, {"hair", "resolve_tiles_near"}, in, pool_->hair_arguments, kTileArgs);

    cmd.begin_render_pass({.color_targets = {pool_->scene}, .clear_colors = {kLoad}, .depth_target = pool_->depth, .clear_depth = false,
                           .width = pool_->desc.width, .height = pool_->desc.height, .debug_name = "hair_blend"});
    if (gpu_.bind(cmd, {"hair_blend", "vs"}, "fs", {.colours = {Format::RGBA16_FLOAT}, .depth = Format::D32_FLOAT,
                                                   .depth_compare = rhi::CompareOp::Always})) {
        cmd.draw_indirect(pool_->hair_arguments, kDrawArgs);
    }
    cmd.end_render_pass();

    const auto old_history = pool_->hair_history[clock_.frame & 1u], result = pool_->hair_history[1u - (clock_.frame & 1u)];
    gpu_.dispatch(cmd, {"hair_temporal", "cs"}, {{"scene_tex", pool_->scene}, {"bare_tex", bare}, {"history_tex", old_history}, {"output_tex", result}},
                  groups(pool_->desc.width, 8), groups(pool_->desc.height, 8));
    return result;
}

} // namespace yr::render::portrait
