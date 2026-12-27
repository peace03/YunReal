// Phase J-3: render::SkinShading (skin_shading.hpp): surface upload and the two graph passes.
#include "skin_shading_impl.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

namespace yr::render {

namespace {

constexpr u32 kMaxLights = 6;
constexpr u32 kMaxDraws = 16;

using F4 = std::array<f32, 4>;

/// SkinConstants of shaders/skin/skin_common.slang.
struct alignas(16) ConstantsGpu {
    std::array<f32, 16> view_proj{}, model{};
    std::array<std::array<f32, 16>, 4> light_view_proj{};
    F4 csm_splits{}, csm_params{};
    std::array<F4, kMaxLights> light_pos{}, light_color{};
    F4 camera{}, forward{}, screen{}, planes{};
    F4 tone{}, lips{}, surface{}, detail{}, scatter{}, brow{};
    F4 head{}, mouth{}, nose{}, chin{};
    std::array<F4, 2> eye{}, lid_upper{}, lid_lower{}, ball{};
    F4 iris{}, iris_inner{}, sclera{}, eye_look{}, gaze{};
    F4 fold_left{}, fold_right{}, fold{};
    F4 flush{}, lid_paint{}, lip_paint{}, wet{};
    std::array<F4, 2> brow_line{};
    F4 brow_shape{};
    std::array<F4, 16> lid_heights{}; ///< per eye: 16 upper, 16 lower
    F4 scalp{};
};
static_assert(sizeof(ConstantsGpu) <= kSkinSlotBytes);

struct alignas(16) BlurGpu {
    F4 params{}; ///< xy step in uv per millimetre at 1 m, z frame noise, w orthographic
    F4 screen{}; ///< xy resolution
    std::array<F4, kSkinKernelTaps> kernel{};
};
static_assert(sizeof(BlurGpu) <= kSkinSlotBytes);

[[nodiscard]] F4 vec(const Vec3& v, f32 w) { return {v.x, v.y, v.z, w}; }
[[nodiscard]] F4 vec(const std::array<f32, 3>& v, f32 w) { return {v[0], v[1], v[2], w}; }

struct Job {
    SkinDraw draw;
    u64 slot = 0;
    ConstantsGpu c;
};

/// The strongest lights at `centre`: the sun (w 0) first, then point lights (w 1), as deferred_lighting scales them.
void pick_lights(const PbrLightData& lights, const Vec3& centre, ConstantsGpu& c) {
    u32 n = 0;
    const Vec3 ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 len = glm::length(ray);
    const f32 sun = (std::max)(0.0f, lights.sun.intensity_lux) / 30000.0f;
    if (sun > 0.0f && std::isfinite(len) && len > 1e-5f) {
        c.light_pos[n] = vec(-ray / len, 0.0f);
        c.light_color[n++] = {lights.sun.color[0] * sun, lights.sun.color[1] * sun, lights.sun.color[2] * sun, 0.0f};
    }
    struct Point {
        F4 pos, color;
        f32 strength;
    };
    std::vector<Point> points;
    constexpr f32 kLumens = 1.0f / (4.0f * std::numbers::pi_v<f32> * 25.0f);
    for (usize i = 0; i < (std::min)(lights.point_lights.size(), lights.point_light_positions.size()); ++i) {
        const auto& l = lights.point_lights[i];
        const auto& at = lights.point_light_positions[i];
        const Vec3 p(at[0], at[1], at[2]);
        const f32 d2 = glm::dot(p - centre, p - centre), radius = (std::max)(l.radius, 0.05f);
        const f32 k = (std::max)(0.0f, l.intensity_lumens) * kLumens;
        const f32 s = d2 < radius * radius ? k * (std::max)({l.color[0], l.color[1], l.color[2]}) / (d2 + 1.0f) : 0.0f;
        if (s > 0.0f) points.push_back({vec(p, 1.0f), {l.color[0] * k, l.color[1] * k, l.color[2] * k, radius}, s});
    }
    std::ranges::sort(points, std::greater{}, &Point::strength);
    for (const Point& p : points) {
        if (n == kMaxLights) break;
        c.light_pos[n] = p.pos;
        c.light_color[n++] = p.color;
    }
    c.csm_params[2] = static_cast<f32>(n);
}

[[nodiscard]] Result<void> insert_pass(RenderGraph& graph, const RdgPassDesc& desc, RdgPassCallback cb) {
    // Right after the opaque lighting: sky haze, fog and hair come on top of the new pixels.
    for (const char* anchor : {"sky_atmosphere", "volumetric_fog", "hair_lighting", "taa"}) {
        auto added = graph.add_pass_before(anchor, desc, cb);
        if (added || added.error().code != ErrorCode::NotFound) return added;
    }
    return graph.add_pass(desc, std::move(cb));
}

} // namespace

SkinShading::SkinShading() : impl_(std::make_unique<Impl>()) {}
SkinShading::~SkinShading() = default;
SkinShadingStats SkinShading::stats() const noexcept { return impl_->stats; }

void SkinShading::destroy(rhi::IRhiDevice& device) {
    if (!impl_->ubo.is_valid()) return;
    device.wait_idle();
    impl_->release(device);
}

Result<u32> SkinShading::add_surface(rhi::IRhiDevice& device, std::span<const Vec3> positions, std::span<const Vec3> normals,
                                     std::span<const f32> thickness_m, std::span<const u32> folds) {
    if (positions.empty() || normals.size() != positions.size() || (!thickness_m.empty() && thickness_m.size() != positions.size()) ||
        (!folds.empty() && folds.size() != positions.size())) {
        return make_error(ErrorCode::InvalidArgument, "Skin surface arrays are empty or do not match.");
    }
    if (!impl_->ready) {
        if (auto r = impl_->create(device); !r) {
            device.wait_idle();
            impl_->release(device);
            return std::unexpected(r.error());
        }
    }
    std::vector<F4> data(positions.size() * 2u);
    for (usize i = 0; i < positions.size(); ++i) {
        data[2 * i] = vec(positions[i], thickness_m.empty() ? 1.0f : thickness_m[i]);
        data[2 * i + 1] = vec(normals[i], 0.0f);
        if (!folds.empty()) std::memcpy(&data[2 * i + 1][3], &folds[i], sizeof(u32));
    }
    const u64 bytes = data.size() * sizeof(F4);
    auto b = device.create_buffer({.size_bytes = bytes, .storage_buffer = true, .debug_name = "skin_bind"});
    if (!b) return std::unexpected(b.error());
    if (auto r = device.upload_buffer(*b, {reinterpret_cast<const u8*>(data.data()), bytes}); !r) {
        device.destroy_buffer(*b);
        return std::unexpected(r.error());
    }
    const u32 id = impl_->next_id++;
    impl_->surfaces.emplace(id, Impl::Surface{.bind = *b, .bytes = bytes});
    return id;
}

void SkinShading::remove_surface(rhi::IRhiDevice& device, u32 surface) {
    if (const auto it = impl_->surfaces.find(surface); it != impl_->surfaces.end()) {
        device.destroy_buffer(it->second.bind);
        impl_->surfaces.erase(it);
    }
}

Result<bool> SkinShading::register_with_rdg(RenderGraph& graph, const PbrCameraData& camera, const PbrLightData& lights,
                                            std::span<const SkinDraw> draws, std::function<HairSunShadow()> shadow) {
    Impl* impl = impl_.get();
    impl->stats = {};
    const f32 proj11 = std::abs(camera.proj[5]) > 1e-6f ? std::abs(camera.proj[5]) : 1.0f;
    const f32 aspect = static_cast<f32>((std::max)(camera.width, 1u)) / static_cast<f32>((std::max)(camera.height, 1u));
    const std::array<f32, 3> eye_at = camera.shading_eye();
    std::vector<Job> jobs;
    std::vector<Impl::LashJob> lash_jobs;
    f32 width = 1.0f;
    bool half = false;
    for (const SkinDraw& d : draws) {
        const auto it = impl->surfaces.find(d.surface);
        if (it == impl->surfaces.end() || !d.material || jobs.size() >= kMaxDraws) continue;
        const SkinMaterial& m = *d.material;
        Job job{.draw = d, .slot = impl->take_slot(), .c = {}};
        ConstantsGpu& c = job.c;
        c.view_proj = camera.view_proj;
        c.model = d.model;
        Mat4 model;
        std::memcpy(&model, d.model.data(), sizeof(model));
        c.csm_params = {0.0f, 1.0f / 1024.0f, 0.0f, 0.0f};
        pick_lights(lights, Vec3(model * Vec4(m.head, 1.0f)), c);
        c.camera = {eye_at[0], eye_at[1], eye_at[2], (std::max)(camera.ibl_intensity, 0.0f)};
        const Vec3 fwd = glm::normalize(-Vec3(camera.view[2], camera.view[6], camera.view[10]));
        c.forward = vec(fwd, 0.0f);
        c.screen = {static_cast<f32>(camera.width), static_cast<f32>(camera.height), static_cast<f32>(camera.frame_index & 63u), camera.orthographic() ? 1.0f : 0.0f};
        c.planes = {camera.position[0], camera.position[1], camera.position[2], 0.0f};
        c.tone = vec(m.color, m.map_strength);
        c.lips = vec(m.lips, m.lips_strength);
        c.surface = {m.roughness, m.roughness_map, m.bump, m.oil};
        c.detail = {1.0f / (std::max)(m.tile_m, 0.001f), m.blotches, m.redness, 0.028f * m.specular};
        c.scatter = {m.scatter, m.transmission, m.scatter_width, m.lash_line};
        c.brow = vec(m.brow_color, m.brow_strength);
        c.head = vec(m.head, m.head_height);
        c.mouth = vec(m.mouth, m.mouth_half_width);
        c.nose = vec(m.nose, 0.0f);
        c.chin = vec(m.chin, 0.0f);
        for (usize i = 0; i < 2; ++i) {
            c.eye[i] = vec(m.eyes[i].centre, m.eyes[i].half_width);
            const bool moved = d.face && d.face->lids;
            c.lid_upper[i] = vec(moved ? d.face->upper[i] : m.eyes[i].upper, 0.0f);
            c.lid_lower[i] = vec(moved ? d.face->lower[i] : m.eyes[i].lower, 0.0f);
            c.ball[i] = vec(m.eyes[i].ball, m.eyes[i].radius);
        }
        c.iris = vec(m.iris, m.iris_radius_m);
        c.iris_inner = vec(m.iris_inner, m.pupil);
        c.sclera = vec(m.sclera, m.veins);
        c.eye_look = {m.eye_roughness, m.lid_shadow, m.seed, 0.0f};
        c.gaze = {m.gaze_rad[0], m.gaze_rad[1], 0.0f, 0.0f};
        if (d.face) {
            c.fold_left = d.face->fold_left;
            c.fold_right = d.face->fold_right;
            c.fold = {d.face->fold_strength, d.face->tension.is_valid() ? d.face->fold_tension : 0.0f, 0.0f, 0.0f};
        }
        const SkinPortrait& look = m.portrait;
        if (look.enabled) {
            c.flush = vec(look.flush_color, look.flush);
            c.lid_paint = {look.lid_tint, look.crease_m, look.crease_shade, look.limbus};
            if (d.face && d.face->lids) { // the crease of a closing lid unfolds
                f32 open = 0.0f;
                for (usize i = 0; i < 2; ++i) open += 0.5f * (d.face->upper[i][0] - d.face->lower[i][0]) / (std::max)(m.eyes[i].upper[0] - m.eyes[i].lower[0], 1e-4f);
                c.lid_paint[2] *= glm::mix(0.25f, 1.0f, std::clamp(open, 0.0f, 1.0f));
            }
            c.lip_paint = {look.lip_gradient, look.lip_lines, look.lip_gloss, look.brow_tint};
            c.wet = {look.catchlight, look.tear, look.brow_drop, look.brow_tilt};
            c.brow_shape = vec(look.brow_color, look.brow_arch);
            c.scalp = {d.scalp[0] > 0.0f ? look.scalp_shade : 0.0f, d.scalp[0], d.scalp[1], d.scalp[2]};
            for (usize i = 0; i < 2; ++i) {
                c.brow_line[i] = {look.brow_inner[i], look.brow_outer[i], look.brow_height, look.brow_half};
                // The skin is painted in its rest shape; only the eyeball sees the margins move.
                const auto& curve = d.eye && d.face && d.face->lids ? d.face->curve[i] : m.eyes[i].curve;
                std::memcpy(&c.lid_heights[8 * i], curve.data(), sizeof(curve));
            }
        }
        if (d.lashes != 0 || (d.eye && m.lash_ao > 0.0f)) {
            const f32 scale = glm::length(Vec3(model[0]));
            const f32 depth = glm::dot(Vec3(model * Vec4(m.head, 1.0f)) - Vec3(camera.position[0], camera.position[1], camera.position[2]), fwd);
            const f32 per_px = 2.0f / (proj11 * static_cast<f32>((std::max)(camera.height, 1u))); // metres at 1 m
            const f32 px = per_px * (camera.orthographic() ? 1.0f : (std::max)(depth, 0.02f));
            const auto lod = lash_lod(2.0f * (std::max)(m.eyes[0].half_width, m.eyes[1].half_width) * scale / px);
            c.eye_look[3] = m.lash_ao * (1.0f - lod[2]);
            if (look.enabled) c.lip_paint[3] = glm::mix((std::max)(look.brow_tint, 0.8f * look.brow_opacity), look.brow_tint, lod[0]); // far away the shade is the brow
            if (d.lashes != 0 && depth > 0.0f) {
                c.scatter[3] = m.lash_line * glm::mix(look.enabled ? 0.85f : 0.35f, 1.0f, lod[2]); // the strands replace the painted ones
                const auto set = impl->lashes.find(d.lashes);
                if (lod[2] < 1.0f && set != impl->lashes.end()) {
                    Impl::LashJob lash{.lashes = d.lashes, .skin_slot = job.slot, .slot = impl->take_slot(), .vertices = d.vertex_buffer, .c = {}};
                    Mat4 head;
                    std::memcpy(&head, d.head.data(), sizeof(head));
                    f32 lid = 0.02f;
                    for (usize i = 0; i < 2; ++i) {
                        lash.c.ball[i] = vec(Vec3(head * Vec4(m.eyes[i].ball, 1.0f)), 0.0f);
                        if (m.eyes[i].half_width > 0.0f) lid = 2.3f * m.eyes[i].half_width;
                    }
                    lash.c.color = vec(m.lash_color, m.lash_width_m * scale);
                    lash.c.params = {lod[0], lod[1], per_px, 0.0f};
                    lash.c.card[3] = m.lash_width_m / lid;
                    lash.c.brow = vec(look.brow_color, look.brow_width_m * scale);
                    lash.c.brow_look[0] = look.brow_opacity;
                    if (lod[0] > 0.0f) impl->stats.lash_strands += set->second.strands;
                    if (lod[1] > 0.0f) impl->stats.lash_cards += set->second.cards / set->second.columns * 3u;
                    lash_jobs.push_back(lash);
                }
            }
        }
        if (!d.eye) {
            width = m.scatter_width;
            half = half || (m.half_res_scatter && impl->half_resolve_pipe.is_valid());
        }
        ++impl->stats.draws;
        impl->stats.triangles += d.index_count / 3u;
        impl->stats.gpu_bytes += it->second.bytes;
        jobs.push_back(std::move(job));
    }
    if (jobs.empty()) return false;

    // shortcut: one blur width per frame (the last skin's); store it per pixel if characters ever need their own.
    BlurGpu blur;
    blur.kernel = skin_scatter_kernel();
    const f32 per_metre = 0.5f * proj11 * width * 0.001f; // uv height per millimetre of skin at 1 m (orthographic: anywhere)
    blur.params = {per_metre / aspect, 0.0f, static_cast<f32>(camera.frame_index & 63u), camera.orthographic() ? 1.0f : 0.0f};
    const u32 half_w = (camera.width + 1u) / 2u, half_h = (camera.height + 1u) / 2u;
    blur.screen = {static_cast<f32>(camera.width), static_cast<f32>(camera.height), static_cast<f32>(half_w), static_cast<f32>(half_h)};
    BlurGpu blur_v = blur;
    blur_v.params[0] = 0.0f;
    blur_v.params[1] = per_metre;
    const u64 slot_h = impl->take_slot(), slot_v = impl->take_slot();

    for (const RdgResourceDesc& r : {RdgResourceDesc{.name = "skin_diffuse", .format = "RGBA16_FLOAT"},
                                     RdgResourceDesc{.name = "skin_specular", .format = "R11G11B10_FLOAT"},
                                     RdgResourceDesc{.name = "skin_albedo", .format = "RGBA8_UNORM"},
                                     RdgResourceDesc{.name = "skin_blurred", .format = "RGBA16_FLOAT"},
                                     RdgResourceDesc{.name = "skin_half_across", .format = "RGBA16_FLOAT", .scale = 0.5f},
                                     RdgResourceDesc{.name = "skin_half_down", .format = "RGBA16_FLOAT", .scale = 0.5f}}) {
        if (!half && r.scale != 1.0f) continue;
        if (half && r.name == "skin_blurred") continue;
        if (auto a = graph.add_resource(r); !a && a.error().code != ErrorCode::AlreadyExists) return std::unexpected(a.error());
    }
    auto shade = [impl, jobs, shadow](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        const HairSunShadow s = shadow();
        if (!s.ibl.irradiance_cubemap.is_valid() || !s.ibl.prefilter_cubemap.is_valid() || !s.ibl.brdf_lut.is_valid()) {
            return make_error(ErrorCode::InvalidArgument, "Skin shading needs a baked IBL.");
        }
        const bool csm = s.csm.cascade_count > 0u && s.csm.shadow_array_tex.is_valid();
        const auto gtao = ctx.texture("gtao");
        const rhi::ClearColor zero{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}};
        for (Job job : jobs) {
            ConstantsGpu& c = job.c;
            if (csm) {
                c.light_view_proj = s.csm.light_view_proj;
                c.csm_splits = s.csm.split_depths;
                c.csm_params[0] = static_cast<f32>((std::min)(s.csm.cascade_count, CsmCascadeData::kMaxCascades));
                c.csm_params[1] = s.texel;
            }
            c.csm_params[3] = s.prefilter_max_mip;
            if (auto r = ctx.device->upload_buffer(impl->ubo, {reinterpret_cast<const u8*>(&c), sizeof(c)}, job.slot); !r) return r;
        }
        cmd.begin_render_pass({.color_targets = {ctx.texture("skin_diffuse"), ctx.texture("skin_specular"), ctx.texture("skin_albedo")},
                               .clear_colors = {zero, zero, zero}, .depth_target = ctx.texture("depth"), .clear_depth = false,
                               .width = ctx.width, .height = ctx.height, .debug_name = "skin_surface"});
        for (const Job& job : jobs) {
            const SkinMaterial& m = *job.draw.material;
            const bool folds = !job.draw.eye && job.c.fold[0] > 0.0f && impl->folds_pipe.is_valid();
            const rhi::PipelineHandle portrait = !m.portrait.enabled ? rhi::PipelineHandle{} : job.draw.eye ? impl->portrait_eye_pipe
                                                 : folds ? impl->portrait_folds_pipe : impl->portrait_pipe;
            cmd.set_pipeline(portrait.is_valid() ? portrait : job.draw.eye ? impl->eye_pipe : folds ? impl->folds_pipe : impl->skin_pipe);
            if (folds) cmd.set_storage_buffer(0, 13, job.draw.face->tension.is_valid() ? job.draw.face->tension : impl->no_tension);
            cmd.set_uniform_buffer(0, 0, impl->ubo, job.slot, kSkinSlotBytes);
            cmd.set_storage_buffer(0, 1, impl->surfaces.at(job.draw.surface).bind);
            cmd.set_texture(0, 2, m.color_tex.is_valid() ? m.color_tex : impl->flat_color);
            cmd.set_texture(0, 3, m.gray_tex.is_valid() ? m.gray_tex : impl->flat_gray);
            cmd.set_texture(0, 4, m.normal_tex.is_valid() ? m.normal_tex : impl->flat_normal);
            cmd.set_texture(0, 5, gtao.is_valid() ? gtao : impl->flat_white);
            cmd.set_texture(0, 6, s.ibl.irradiance_cubemap);
            cmd.set_texture(0, 7, s.ibl.prefilter_cubemap);
            cmd.set_texture(0, 8, s.ibl.brdf_lut);
            cmd.set_texture(0, 9, csm ? s.csm.shadow_array_tex : impl->no_shadow);
            cmd.set_sampler(0, 10, impl->clamp);
            cmd.set_sampler(0, 11, impl->repeat);
            cmd.set_sampler(0, 12, impl->shadow_cmp);
            cmd.set_vertex_buffer(0, job.draw.vertex_buffer);
            cmd.set_index_buffer(job.draw.index_buffer, 0, true);
            cmd.draw_indexed({.index_count = job.draw.index_count, .first_index = job.draw.first_index});
        }
        cmd.end_render_pass();
        return {};
    };
    auto scatter = [impl, blur, blur_v, slot_h, slot_v, half, half_w, half_h](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) -> Result<void> {
        for (const auto& [data, slot] : {std::pair{&blur, slot_h}, std::pair{&blur_v, slot_v}}) {
            if (auto r = ctx.device->upload_buffer(impl->ubo, {reinterpret_cast<const u8*>(data), sizeof(BlurGpu)}, slot); !r) return r;
        }
        const rhi::ClearColor zero{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}}, keep{.should_clear = false};
        if (half) {
            const auto pass = [&](const char* target, rhi::PipelineHandle pipe, u64 slot, const char* from, u32 w, u32 h, rhi::ClearColor clear) {
                cmd.begin_render_pass({.color_targets = {ctx.texture(target)}, .clear_colors = {clear}, .width = w, .height = h, .debug_name = clear.should_clear ? "skin_blur" : "skin_resolve"});
                cmd.set_pipeline(pipe);
                cmd.set_uniform_buffer(0, 0, impl->ubo, slot, kSkinSlotBytes);
                cmd.set_texture(0, 2, ctx.texture(from));
            };
            pass("skin_half_across", impl->half_across_pipe, slot_h, "skin_diffuse", half_w, half_h, zero);
            cmd.set_sampler(0, 10, impl->clamp);
            cmd.draw({.vertex_count = 3u});
            cmd.end_render_pass();
            pass("skin_half_down", impl->half_down_pipe, slot_v, "skin_half_across", half_w, half_h, zero);
            cmd.set_texture(0, 3, ctx.texture("skin_diffuse"));
            cmd.set_sampler(0, 10, impl->clamp);
            cmd.draw({.vertex_count = 3u});
            cmd.end_render_pass();
            pass("hdr_lit", impl->half_resolve_pipe, slot_v, "skin_diffuse", ctx.width, ctx.height, keep);
            cmd.set_texture(0, 3, ctx.texture("skin_specular"));
            cmd.set_texture(0, 4, ctx.texture("skin_albedo"));
            cmd.set_texture(0, 5, ctx.texture("gbuffer_emissive"));
            cmd.set_texture(0, 6, ctx.texture("skin_half_down"));
            cmd.draw({.vertex_count = 3u});
            cmd.end_render_pass();
            return {};
        }
        cmd.begin_render_pass({.color_targets = {ctx.texture("skin_blurred")}, .clear_colors = {zero}, .width = ctx.width, .height = ctx.height,
                               .debug_name = "skin_blur"});
        cmd.set_pipeline(impl->blur_pipe);
        cmd.set_uniform_buffer(0, 0, impl->ubo, slot_h, kSkinSlotBytes);
        cmd.set_texture(0, 2, ctx.texture("skin_diffuse"));
        cmd.set_sampler(0, 10, impl->clamp);
        cmd.draw({.vertex_count = 3u});
        cmd.end_render_pass();
        cmd.begin_render_pass({.color_targets = {ctx.texture("hdr_lit")}, .clear_colors = {keep}, .width = ctx.width, .height = ctx.height,
                               .debug_name = "skin_resolve"});
        cmd.set_pipeline(impl->resolve_pipe);
        cmd.set_uniform_buffer(0, 0, impl->ubo, slot_v, kSkinSlotBytes);
        cmd.set_texture(0, 2, ctx.texture("skin_blurred"));
        cmd.set_texture(0, 3, ctx.texture("skin_specular"));
        cmd.set_texture(0, 4, ctx.texture("skin_albedo"));
        cmd.set_texture(0, 5, ctx.texture("gbuffer_emissive"));
        cmd.set_sampler(0, 10, impl->clamp);
        cmd.draw({.vertex_count = 3u});
        cmd.end_render_pass();
        return {};
    };
    if (auto r = insert_pass(graph, {.name = "skin_shading", .type = RdgPassType::Graphics, .shader = "shaders/skin/skin_surface.slang",
                                     .reads = {"shadow_cascades", "gtao", "hdr_lit"},
                                     .writes = {"skin_diffuse", "skin_specular", "skin_albedo", "depth"}},
                             std::move(shade));
        !r) {
        return std::unexpected(r.error());
    }
    if (auto r = insert_pass(graph, {.name = "skin_scatter", .type = RdgPassType::Graphics, .shader = "shaders/skin/skin_scatter.slang",
                                     .reads = {"skin_diffuse", "skin_specular", "skin_albedo", "gbuffer_emissive"},
                                     .writes = half ? std::vector<std::string>{"skin_half_across", "skin_half_down", "hdr_lit"}
                                                    : std::vector<std::string>{"skin_blurred", "hdr_lit"}},
                             std::move(scatter));
        !r) {
        return std::unexpected(r.error());
    }
    if (!lash_jobs.empty()) {
        auto lashes = [impl, lash_jobs, shadow = std::move(shadow)](rhi::IRhiCommandList& cmd, const RdgExecutionContext& ctx) {
            return impl->draw_lashes(cmd, ctx, shadow(), lash_jobs);
        };
        if (auto r = insert_pass(graph, {.name = "skin_lashes", .type = RdgPassType::Graphics, .shader = "shaders/skin/skin_lashes.slang",
                                         .reads = {"shadow_cascades", "skin_diffuse"}, .writes = {"hdr_lit", "depth"}},
                                 std::move(lashes));
            !r) {
            return std::unexpected(r.error());
        }
    }
    return true;
}

} // namespace yr::render
