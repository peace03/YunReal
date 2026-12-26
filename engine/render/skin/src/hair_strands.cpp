// Phase J-1: per-frame part of render::HairStrands (hair_strands.hpp): lights in the head's frame, level of
// detail, and the two render graph passes.
#include "hair_strands_gpu.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace yr::render {

using namespace hair_detail;

namespace {

/// Share of the strands drawn: all of them while a pixel covers less than this many metres.
constexpr f32 kFullDetailPixel = 0.0006f;
constexpr f32 kMinShare = 0.05f;
/// Fragment weight falls by e over this distance: strands behind the front ones by more fade out of the mix.
constexpr f32 kWeightDepth = 0.004f;
constexpr u32 kSolidShare = 3; ///< one in this many, two pixels wide, fills the solid depth
constexpr u32 kFrontShare = 4; ///< one strand in this many finds the front depth

[[nodiscard]] std::array<f32, 16> to_arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), &m, sizeof(a));
    return a;
}
[[nodiscard]] Mat4 to_mat(const std::array<f32, 16>& a) {
    Mat4 m;
    std::memcpy(&m, a.data(), sizeof(m));
    return m;
}
[[nodiscard]] std::array<f32, 4> vec(const Vec3& v, f32 w) { return {v.x, v.y, v.z, w}; }

struct Light {
    std::array<f32, 4> pos{}, color{};
    f32 strength = 0.0f;
};

/// The sun and the point lights that matter most at `centre`, in bind space.
[[nodiscard]] std::vector<Light> pick_lights(const PbrLightData& lights, const Mat4& to_local, const Vec3& centre, bool& sun_first) {
    std::vector<Light> points;
    constexpr f32 kLumens = 1.0f / (4.0f * std::numbers::pi_v<f32> * 25.0f); // as deferred_lighting
    const usize n = (std::min)(lights.point_lights.size(), lights.point_light_positions.size());
    for (usize i = 0; i < n; ++i) {
        const auto& l = lights.point_lights[i];
        const auto& at = lights.point_light_positions[i];
        const Vec3 p(at[0], at[1], at[2]);
        const f32 d2 = glm::dot(p - centre, p - centre);
        const f32 radius = (std::max)(l.radius, 0.05f);
        const f32 k = (std::max)(0.0f, l.intensity_lumens) * kLumens;
        const f32 s = d2 < radius * radius ? k * (std::max)({l.color[0], l.color[1], l.color[2]}) / (d2 + 1.0f) : 0.0f;
        if (!(s > 0.0f)) continue;
        points.push_back({.pos = vec(Vec3(to_local * Vec4(p, 1.0f)), 1.0f),
                          .color = {l.color[0] * k, l.color[1] * k, l.color[2] * k, radius}, .strength = s});
    }
    std::ranges::sort(points, std::greater{}, &Light::strength);
    std::vector<Light> out;
    const Vec3 ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 len = glm::length(ray);
    const f32 scale = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f;
    sun_first = scale > 0.0f && std::isfinite(len) && len > 1e-5f;
    if (sun_first) {
        out.push_back({.pos = vec(glm::normalize(Mat3(to_local) * (-ray / len)), 0.0f),
                       .color = {lights.sun.color[0] * scale, lights.sun.color[1] * scale, lights.sun.color[2] * scale, 0.0f}});
    }
    for (const Light& l : points) {
        if (out.size() < kMaxLights) out.push_back(l);
    }
    return out;
}

[[nodiscard]] Result<void> insert_pass(RenderGraph& graph, const RdgPassDesc& desc, RdgPassCallback cb) {
    auto set = graph.set_pass_callback(desc.name, cb);
    if (set || set.error().code != ErrorCode::NotFound) return set;
    auto added = graph.add_pass_before("taa", desc, cb);
    if (added || added.error().code != ErrorCode::NotFound) return added;
    return graph.add_pass(desc, std::move(cb));
}

struct Job {
    u32 groom = 0;
    u64 slot = 0;
    u32 strands = 0;
    u32 points = 0; ///< drawn per strand
    ConstantsGpu c;
};

} // namespace

HairStrands::HairStrands() : impl_(std::make_unique<Impl>()) {}
HairStrands::~HairStrands() = default;
HairStrands::HairStrands(HairStrands&&) noexcept = default;
HairStrands& HairStrands::operator=(HairStrands&&) noexcept = default;

void HairStrands::remove_groom(rhi::IRhiDevice& device, u32 groom) {
    if (const auto it = impl_->grooms.find(groom); it != impl_->grooms.end()) {
        impl_->release_groom(device, it->second);
        impl_->grooms.erase(it);
    }
}

HairStrandsStats HairStrands::stats() const noexcept { return impl_ ? impl_->stats : HairStrandsStats{}; }

void HairStrands::destroy(rhi::IRhiDevice& device) {
    if (!impl_ || !impl_->ubo.is_valid()) return;
    device.wait_idle();
    impl_->release(device);
}

Result<bool> HairStrands::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, const PbrLightData& lights,
                                            std::span<const HairDraw> draws, std::function<HairSunShadow()> shadow) {
    Impl* impl = impl_.get();
    impl->stats = {};
    std::vector<Job> jobs;
    const Vec3 cam(camera.position[0], camera.position[1], camera.position[2]);
    const Vec3 fwd = glm::normalize(-Vec3(camera.view[2], camera.view[6], camera.view[10]));
    const f32 proj11 = std::abs(camera.proj[5]) > 1e-6f ? std::abs(camera.proj[5]) : 1.0f;
    const f32 pixel = 2.0f / (proj11 * static_cast<f32>((std::max)(camera.height, 1u))); // metres per pixel at 1 m (orthographic: at any distance)
    const bool ortho = camera.near_plane < 0.0f; // PbrCameraData: signed near plane
    for (const HairDraw& d : draws) {
        const auto it = impl->grooms.find(d.groom);
        if (it == impl->grooms.end() || jobs.size() >= kUboSlots / 4u) continue;
        const Groom& g = it->second;
        const Mat4 to_local = glm::inverse(d.head);
        const Vec3 centre = Vec3(d.head * Vec4(g.centre, 1.0f));
        const f32 scale = glm::length(Vec3(d.head[0]));
        const f32 depth = glm::dot(centre - cam, fwd);
        const f32 radius = g.radius * scale;
        if (depth < -radius || glm::length(centre - cam) > camera.far_plane) continue;
        const Vec4 clip = to_mat(camera.view_proj) * Vec4(centre, 1.0f);
        const f32 proj00 = std::abs(camera.proj[0]);
        if (depth > radius && (std::abs(clip.x) > clip.w + radius * (proj00 + 1.0f) * 1.5f || std::abs(clip.y) > clip.w + radius * (proj11 + 1.0f) * 1.5f)) continue;

        // Level of detail: fewer, wider strands and longer segments as pixels grow.
        const f32 px_m = pixel * (ortho ? 1.0f : (std::max)(depth - 0.5f * radius, camera.near_plane)) / scale;
        const f32 share = std::clamp(kFullDetailPixel / px_m, kMinShare, 1.0f);
        // Phase J-3b: thinner than `min_width_px` even so: fewer strands of that width cover the same, down to half of them.
        const f32 width_px = g.info.diameter_m / (share * px_m);
        const f32 thin = g.info.min_width_px > width_px ? (std::max)(width_px / g.info.min_width_px, 0.5f) : 1.0f;
        const u32 strands = std::clamp(static_cast<u32>((std::max)(share * thin, kMinShare) * static_cast<f32>(g.strand_count)), 1u, g.strand_count);
        const u32 stride = std::clamp(static_cast<u32>(1.5f * px_m / g.segment_m), 1u, 4u);
        const u32 pts = (g.info.points - 2u) / stride + 2u;

        bool sun_first = false;
        const auto picked = pick_lights(lights, to_local, centre, sun_first);
        const Vec3 local_cam(to_local * Vec4(cam, 1.0f));
        const Vec3 ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
        Job job{.groom = d.groom, .strands = strands, .points = pts, .c = {}};
        ConstantsGpu& c = job.c;
        c.view_proj = camera.view_proj;
        c.prev_view_proj = camera.prev_view_proj;
        c.inv_view_proj = camera.inv_view_proj;
        c.head = to_arr(d.head);
        c.world_to_prev = to_arr(d.prev_head * to_local);
        c.world_to_bind = to_arr(to_local);
        for (usize i = 0; i < picked.size(); ++i) {
            c.light_pos[i] = picked[i].pos;
            c.light_color[i] = picked[i].color;
        }
        c.csm_params = {0.0f, 1.0f / 1024.0f, (std::max)(camera.ibl_intensity, 0.0f), 0.0f};
        c.sun_world = sun_first ? vec(-glm::normalize(ray), 1.0f) : std::array<f32, 4>{0.0f, 1.0f, 0.0f, 0.0f};
        c.cam_local = vec(local_cam, ortho ? pixel / scale : pixel);
        c.cam_world = vec(cam, 1.0f / kWeightDepth);
        c.cam_forward = vec(fwd, depth);
        c.bounds_min = vec(g.lo, g.info.diameter_m);
        c.bounds_step = vec(g.step, g.info.tip_taper);
        c.vol_origin = vec(g.info.volume_origin, g.info.volume_cell_m);
        c.vol_size = {g.info.volume_size.x, g.info.volume_size.y, g.info.volume_size.z, static_cast<u32>(picked.size())};
        c.draw = {g.info.points, strands, stride, pts};
        c.look = {g.info.roughness, g.info.specular, g.info.tip_lighten, static_cast<f32>(g.strand_count) / static_cast<f32>(strands)};
        c.screen = {static_cast<f32>(camera.width), static_cast<f32>(camera.height), camera.jitter[0], camera.jitter[1]};
        if (g.info.opacity_map) {
            for (usize i = 0; i < picked.size(); ++i) {
                const Vec3 mid = g.info.volume_origin + 0.5f * g.info.volume_cell_m * Vec3(g.info.volume_size);
                const Vec3 at(picked[i].pos[0], picked[i].pos[1], picked[i].pos[2]);
                const f32 far_away = glm::length(at - mid);
                const Vec3 z = picked[i].pos[3] > 0.5f ? (at - mid) / (std::max)(far_away, 1e-4f) : at;
                const Vec3 x = glm::normalize(glm::cross(std::abs(z.y) < 0.9f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f), z));
                // A near light sees the front of the groom larger.
                const f32 spread = picked[i].pos[3] > 0.5f ? far_away / std::sqrt((std::max)(far_away * far_away - g.radius * g.radius, 0.1f * far_away * far_away)) : 1.0f;
                c.opacity_x[i] = vec(x, 1.0f / (1.02f * spread * g.radius));
                c.opacity_y[i] = vec(glm::cross(z, x), 0.0f);
            }
        }
        c.fast = {g.info.opacity_map ? 1.0f : 0.0f, g.info.dual_scattering ? 1.0f : 0.0f, g.radius, 0.0f};
        job.slot = u64{impl->next_slot} * kUboSlotBytes;
        impl->next_slot = (impl->next_slot + 1u) % kUboSlots;
        ++impl->stats.grooms;
        impl->stats.strands += strands;
        impl->stats.strands_total += g.strand_count;
        impl->stats.points += strands * (pts / 2u + 1u);
        impl->stats.triangles += strands * (pts - 1u) * 2u;
        impl->stats.gpu_bytes += g.bytes;
        jobs.push_back(job);
    }
    if (jobs.empty()) return false;
    for (Job& job : jobs) job.c.planes = {camera.near_plane, camera.far_plane, jobs.front().c.cam_forward[3], static_cast<f32>(jobs.size())};

    for (const RdgResourceDesc& r : {RdgResourceDesc{.name = "hair_points_lit", .kind = RdgResourceKind::Buffer},
                                     RdgResourceDesc{.name = "hair_depth", .format = "D32_FLOAT"},
                                     RdgResourceDesc{.name = "hair_front_depth", .format = "D32_FLOAT"},
                                     RdgResourceDesc{.name = "hair_accum_color", .format = "RGBA16_FLOAT"},
                                     RdgResourceDesc{.name = "hair_accum_info", .format = "RGBA16_FLOAT"}}) {
        if (auto a = graph.add_resource(r); !a && a.error().code != ErrorCode::AlreadyExists) return std::unexpected(a.error());
    }

    auto lighting = [impl, jobs, shadow = std::move(shadow)](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        const HairSunShadow s = shadow();
        if (!s.ibl.irradiance_cubemap.is_valid() || !s.ibl.prefilter_cubemap.is_valid()) {
            return make_error(ErrorCode::InvalidArgument, "Hair lighting needs a baked IBL.");
        }
        const bool csm = s.csm.cascade_count > 0u && s.csm.shadow_array_tex.is_valid();
        for (Job job : jobs) {
            const Groom& g = impl->grooms.at(job.groom);
            ConstantsGpu& c = job.c;
            if (csm) {
                c.light_view_proj = s.csm.light_view_proj;
                c.csm_splits = s.csm.split_depths;
                c.csm_params[0] = static_cast<f32>((std::min)(s.csm.cascade_count, CsmCascadeData::kMaxCascades));
                c.csm_params[1] = s.texel;
            }
            c.csm_params[3] = s.prefilter_max_mip;
            if (auto r = ctx.device->upload_buffer(impl->ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, job.slot); !r) return r;
            const bool fast = g.info.opacity_map || g.info.dual_scattering || g.info.min_width_px > 0.0f;
            cmd.set_compute_pipeline(g.info.opacity_map ? impl->opacity_pipe : impl->light_pipe);
            cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kUboSlotBytes);
            cmd.set_storage_buffer(0, 3, g.density);
            if (g.info.opacity_map) {
                cmd.set_storage_buffer(0, 15, g.opacity);
                if (c.vol_size[3] > 0u) cmd.dispatch(kOpacitySize / 8u, kOpacitySize / 8u, c.vol_size[3], "hair_opacity");
            } else {
                cmd.set_storage_buffer(0, 5, g.light);
                const UVec3 groups = (g.info.volume_size + 3u) / 4u;
                cmd.dispatch(groups.x, groups.y, groups.z, "hair_light");
            }
            cmd.set_compute_pipeline(fast ? impl->fast_shade_pipe : impl->shade_pipe);
            if (fast) {
                cmd.set_storage_buffer(0, 8, g.info.opacity_map ? g.opacity : g.light);
                cmd.set_texture(0, 14, impl->scatter_lut);
            }
            cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kUboSlotBytes);
            cmd.set_storage_buffer(0, 1, g.points);
            cmd.set_storage_buffer(0, 2, g.strands);
            cmd.set_storage_buffer(0, 3, g.density);
            cmd.set_storage_buffer(0, 4, g.visibility);
            cmd.set_storage_buffer(0, 6, g.light);
            cmd.set_storage_buffer(0, 7, g.shade);
            cmd.set_texture(0, 9, s.ibl.irradiance_cubemap);
            cmd.set_texture(0, 10, s.ibl.prefilter_cubemap);
            cmd.set_texture(0, 11, csm ? s.csm.shadow_array_tex : impl->no_shadow);
            cmd.set_sampler(0, 12, impl->linear);
            cmd.set_sampler(0, 13, impl->shadow_cmp);
            const u32 n = (job.strands * (job.points / 2u + 1u) + kShadeGroup - 1u) / kShadeGroup;
            cmd.dispatch((std::min)(n, kShadeGroupsX), (n + kShadeGroupsX - 1u) / kShadeGroupsX, 1, "hair_shade");
        }
        return {};
    };
    auto draw = [impl, jobs](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        const auto depth = ctx.texture("depth"), hair_depth = ctx.texture("hair_depth"), front = ctx.texture("hair_front_depth");
        const auto color = ctx.texture("hair_accum_color"), info = ctx.texture("hair_accum_info");
        const auto lit = ctx.texture("hdr_lit"), velocity = ctx.texture("gbuffer_velocity");
        for (const auto t : {depth, hair_depth, front, color, info, lit, velocity}) {
            if (!t.is_valid()) return make_error(ErrorCode::NotFound, "A hair pass target is missing.");
        }
        const auto strands = [&](bool accum, u32 share) {
            for (const Job& job : jobs) {
                const Groom& g = impl->grooms.at(job.groom);
                cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kUboSlotBytes);
                cmd.set_storage_buffer(0, 1, g.points);
                cmd.set_storage_buffer(0, 2, g.strands);
                if (accum) {
                    cmd.set_storage_buffer(0, 8, g.shade);
                    cmd.set_texture(0, 14, front);
                }
                cmd.set_index_buffer(g.indices, 0, true);
                cmd.draw_indexed({.index_count = (job.points - 1u) * 6u, .instance_count = (job.strands + share - 1u) / share});
            }
        };
        cmd.copy_texture(hair_depth, depth);
        const rhi::ClearColor keep{.should_clear = false};
        cmd.begin_render_pass({.color_targets = {lit}, .clear_colors = {keep}, .width = ctx.width, .height = ctx.height,
                               .debug_name = "hair_occlusion"});
        cmd.set_pipeline(impl->occlusion_pipe);
        for (const Job& job : jobs) {
            const Groom& g = impl->grooms.at(job.groom);
            cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kUboSlotBytes);
            cmd.set_storage_buffer(0, 3, g.density);
            cmd.set_storage_buffer(0, 4, g.visibility);
            cmd.set_texture(0, 14, depth);
            cmd.draw({.vertex_count = 3u});
        }
        cmd.end_render_pass();
        cmd.begin_render_pass({.color_targets = {}, .clear_colors = {}, .depth_target = hair_depth, .clear_depth = false,
                               .width = ctx.width, .height = ctx.height, .debug_name = "hair_solid"});
        cmd.set_pipeline(impl->solid_pipe);
        strands(false, kSolidShare);
        cmd.end_render_pass();
        cmd.copy_texture(front, hair_depth);
        cmd.begin_render_pass({.color_targets = {}, .clear_colors = {}, .depth_target = front, .clear_depth = false,
                               .width = ctx.width, .height = ctx.height, .debug_name = "hair_front"});
        cmd.set_pipeline(impl->front_pipe);
        strands(false, kFrontShare);
        cmd.end_render_pass();

        const rhi::ClearColor zero{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}};
        cmd.begin_render_pass({.color_targets = {color, info}, .clear_colors = {zero, zero}, .depth_target = hair_depth,
                               .clear_depth = false, .width = ctx.width, .height = ctx.height, .debug_name = "hair_accum"});
        cmd.set_pipeline(impl->accum_pipe);
        strands(true, 1u);
        cmd.end_render_pass();

        cmd.begin_render_pass({.color_targets = {lit}, .clear_colors = {keep}, .width = ctx.width, .height = ctx.height,
                               .debug_name = "hair_resolve"});
        cmd.set_pipeline(impl->resolve_pipe);
        cmd.set_texture(0, 15, color);
        cmd.set_texture(0, 16, info);
        cmd.draw({.vertex_count = 3u});
        cmd.end_render_pass();

        cmd.begin_render_pass({.color_targets = {velocity}, .clear_colors = {keep}, .depth_target = depth, .clear_depth = false,
                               .width = ctx.width, .height = ctx.height, .debug_name = "hair_surface"});
        cmd.set_pipeline(impl->surface_pipe);
        for (const Job& job : jobs) {
            cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kUboSlotBytes);
            cmd.set_texture(0, 16, info);
            cmd.draw({.vertex_count = 3u});
        }
        cmd.end_render_pass();
        return {};
    };
    if (auto r = insert_pass(graph, {.name = "hair_lighting", .type = RdgPassType::Compute, .shader = "shaders/hair/hair_light.slang",
                                     .reads = {"shadow_cascades", "hdr_lit"}, .writes = {"hair_points_lit"}},
                             std::move(lighting));
        !r) {
        return std::unexpected(r.error());
    }
    if (auto r = insert_pass(graph, {.name = "hair_strands", .type = RdgPassType::Graphics, .shader = "shaders/hair/hair_draw.slang",
                                     .reads = {"hair_points_lit"},
                                     .writes = {"hair_depth", "hair_front_depth", "hair_accum_color", "hair_accum_info", "hdr_lit",
                                                "gbuffer_velocity", "depth"}},
                             std::move(draw));
        !r) {
        return std::unexpected(r.error());
    }
    return true;
}

} // namespace yr::render
