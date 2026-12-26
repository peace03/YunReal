#include "pbr_shader_utils.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <numeric>
#include <string>
#include <system_error>
#include <utility>

namespace yr::render::pbr_detail {

namespace {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] bool has_pbr_shaders(const std::filesystem::path& dir) {
    std::error_code ec;
    return std::filesystem::is_directory(dir, ec) && !ec &&
           std::filesystem::is_regular_file(dir / "deferred_lighting.slang", ec) && !ec &&
           std::filesystem::is_regular_file(dir / "gbuffer.slang", ec) && !ec;
}

[[nodiscard]] std::filesystem::path search_upward_for_shaders(std::filesystem::path base) {
    std::error_code ec;
    for (int i = 0; i < 8; ++i) {
        const auto candidate = base / "shaders" / "pbr";
        if (has_pbr_shaders(candidate)) {
            return candidate.lexically_normal();
        }
        if (base.has_parent_path() && base.parent_path() != base) {
            base = base.parent_path();
        } else {
            break;
        }
    }
    return {};
}

[[nodiscard]] u64 align_up(u64 value, u64 alignment) noexcept {
    return (value + (alignment - 1ull)) & ~(alignment - 1ull);
}

[[nodiscard]] Vec3 safe_normalize(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 len = glm::length(v);
    if (!std::isfinite(len) || len < 1e-5f) {
        return fallback;
    }
    return v / len;
}

} // namespace

Result<void> RingBufferArena::initialize(rhi::IRhiDevice& device,
                                         u64 capacity_bytes,
                                         bool uniform_buffer,
                                         bool storage_buffer,
                                         std::string_view debug_name) {
    destroy(device);
    const u64 aligned_cap = align_up((std::max)(capacity_bytes, kUboAlignment), kUboAlignment);
    auto buf_res = device.create_buffer({
        .size_bytes = aligned_cap,
        .uniform_buffer = uniform_buffer,
        .storage_buffer = storage_buffer,
        .debug_name = std::string(debug_name) + "_p0",
    });
    if (!buf_res) {
        return std::unexpected(buf_res.error());
    }
    default_page_capacity_ = aligned_cap;
    uniform_buffer_ = uniform_buffer;
    storage_buffer_ = storage_buffer;
    debug_name_ = std::string(debug_name);
    pages_.push_back(Page{
        .buffer = *buf_res,
        .capacity = aligned_cap,
        .cursor = 0,
        .used_epoch = device.completed_submission_count(),
    });
    return {};
}

Result<BufferSlice> RingBufferArena::upload(rhi::IRhiDevice& device,
                                            std::span<const u8> data,
                                            u64 alignment) {
    if (pages_.empty() || !pages_.front().buffer.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "RingBufferArena is not initialized.");
    }
    if (data.empty()) {
        return BufferSlice{.buffer = pages_.front().buffer, .offset_bytes = 0, .size_bytes = kUboAlignment};
    }

    const u64 aligned_size = align_up(static_cast<u64>(data.size()), kUboAlignment);
    const u64 epoch = device.completed_submission_count();

    // Start offset: next multiple of `alignment` (not necessarily a power of two).
    const auto start_of = [alignment](u64 cursor) { return (cursor + alignment - 1ull) / alignment * alignment; };
    Page* target_page = nullptr;
    for (auto& page : pages_) {
        if (page.used_epoch == epoch && start_of(page.cursor) + aligned_size <= page.capacity) {
            target_page = &page;
            break;
        }
    }
    if (!target_page) {
        for (auto& page : pages_) {
            if (page.used_epoch < epoch && aligned_size <= page.capacity) {
                page.cursor = 0;
                page.used_epoch = epoch;
                target_page = &page;
                break;
            }
        }
    }
    if (!target_page) {
        const u64 new_cap = (std::max)(default_page_capacity_, aligned_size);
        auto buf_res = device.create_buffer({
            .size_bytes = new_cap,
            .uniform_buffer = uniform_buffer_,
            .storage_buffer = storage_buffer_,
            .debug_name = debug_name_ + "_p" + std::to_string(pages_.size()),
        });
        if (!buf_res) {
            return std::unexpected(buf_res.error());
        }
        pages_.push_back(Page{
            .buffer = *buf_res,
            .capacity = new_cap,
            .cursor = 0,
            .used_epoch = epoch,
        });
        target_page = &pages_.back();
    }

    const u64 offset = start_of(target_page->cursor);
    if (auto res = device.upload_buffer(target_page->buffer, data, offset); !res) {
        return std::unexpected(res.error());
    }
    target_page->cursor = offset + aligned_size;
    return BufferSlice{
        .buffer = target_page->buffer,
        .offset_bytes = offset,
        .size_bytes = aligned_size,
    };
}

void RingBufferArena::destroy(rhi::IRhiDevice& device) {
    for (auto& page : pages_) {
        if (page.buffer.is_valid()) {
            device.destroy_buffer(page.buffer);
            page.buffer = {};
        }
    }
    pages_.clear();
}

Result<InstanceUpload> upload_draw_instances(rhi::IRhiDevice& device,
                                             RingBufferArena& arena,
                                             std::span<const PbrDrawItem> draws) {
    InstanceUpload out{};
    out.first.resize(draws.size(), 0u);
    out.count.resize(draws.size(), 0u);
    std::vector<InstanceDataGpu> gpu;
    auto push = [&](const std::array<f32, 16>& model, const std::array<f32, 16>& prev, f32 seed) {
        auto normal = compute_normal_matrix(model);
        normal[15] = seed; // shaders cast normal_matrix to 3x3; gbuffer.slang reads the seed from here
        gpu.push_back({.model = model, .prev_model = prev, .normal_matrix = normal});
    };
    for (usize i = 0; i < draws.size(); ++i) {
        const PbrDrawItem& d = draws[i];
        if (!d.vertex_buffer.is_valid() || !d.index_buffer.is_valid() || d.index_count == 0u) {
            continue;
        }
        out.first[i] = static_cast<u32>(gpu.size());
        if (d.instances.empty()) {
            push(d.model_matrix, d.prev_model_matrix, 0.0f);
        }
        for (const auto& inst : d.instances) {
            push(inst.model, inst.prev_model, inst.variation_seed);
        }
        out.count[i] = static_cast<u32>(gpu.size()) - out.first[i];
    }
    if (gpu.empty()) {
        gpu.emplace_back(); // keep the StructuredBuffer binding valid for an empty pass
    }
    // Start on an element boundary that is also UBO-aligned (lcm(192, 256) = 768), so the page can
    // be bound whole and `first` indexes it directly.
    constexpr u64 kStride = sizeof(InstanceDataGpu);
    constexpr u64 kInstanceAlignment = std::lcm(kStride, kUboAlignment);
    auto slice = arena.upload(device,
                              std::span<const u8>(reinterpret_cast<const u8*>(gpu.data()), gpu.size() * kStride),
                              kInstanceAlignment);
    if (!slice) {
        return std::unexpected(slice.error());
    }
    const u32 base = static_cast<u32>(slice->offset_bytes / kStride);
    for (usize i = 0; i < draws.size(); ++i) {
        out.first[i] += base;
    }
    out.slice = BufferSlice{.buffer = slice->buffer, .offset_bytes = 0, .size_bytes = 0};
    return out;
}

Result<std::filesystem::path> resolve_pbr_shader_dir() {
    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto found = search_upward_for_shaders(cwd); !found.empty()) {
            return found;
        }
    }

    // Compile-time source file location fallback for tests launched from build subdirectories.
    const std::filesystem::path this_file = yr::source_path(__FILE__);
    if (this_file.has_parent_path()) {
        if (auto found = search_upward_for_shaders(this_file.parent_path()); !found.empty()) {
            return found;
        }
    }

    return make_error(ErrorCode::NotFound,
                      "Unable to locate shaders/pbr directory from current working directory or source tree.");
}

Result<rhi::ShaderHandle> compile_pbr_shader(rhi::IRhiDevice& device,
                                             asset::IShaderCompiler& compiler,
                                             const std::filesystem::path& shader_dir,
                                             std::string_view file_name,
                                             std::string_view entry_point,
                                             rhi::ShaderStage stage,
                                             std::string_view debug_name,
                                             bool reversed_z,
                                             std::vector<std::string> extra_defines) {
    const std::filesystem::path src_path = shader_dir / std::filesystem::path(file_name);
    const std::filesystem::path common_dir = shader_dir.parent_path() / "common";
    if (reversed_z) {
        extra_defines.insert(extra_defines.begin(), "YR_REVERSED_Z");
    }

    asset::ShaderCompileDesc source{
        .source_path = path_to_utf8(src_path),
        .entry_point = std::string(entry_point),
        .target = asset::ShaderTarget::SpirV,
        .include_dirs = {path_to_utf8(shader_dir), path_to_utf8(common_dir)},
        .defines = std::move(extra_defines),
        .debug_info = true,
    };
    auto compiled = compiler.compile(source);
    if (!compiled) {
        return std::unexpected(compiled.error());
    }

    return device.create_shader({
        .stage = stage,
        .spirv = std::move(compiled->bytecode),
        .entry_point = "main",
        .debug_name = std::string(debug_name),
        .orthographic = asset::shader_variant(std::move(source), std::move(compiled->dependencies), "YR_ORTHOGRAPHIC"),
    });
}

Mat4 mat4_from_array(const std::array<f32, 16>& arr) noexcept {
    Mat4 out(1.0f);
    std::memcpy(glm::value_ptr(out), arr.data(), sizeof(f32) * 16);
    return out;
}

std::array<f32, 16> array_from_mat4(const Mat4& mat) noexcept {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(mat), sizeof(f32) * 16);
    return out;
}

std::array<f32, 16> compute_normal_matrix(const std::array<f32, 16>& model_arr) noexcept {
    const Mat4 model = mat4_from_array(model_arr);
    const Mat3 upper(model);
    const f32 det = glm::determinant(upper);
    if (!std::isfinite(det) || std::abs(det) <= 1e-6f) {
        return array_from_mat4(Mat4(1.0f));
    }
    return array_from_mat4(Mat4(glm::transpose(glm::inverse(upper))));
}

u32 compute_mip_levels(u32 size) noexcept {
    u32 levels = 1;
    while (size > 1u) {
        size >>= 1u;
        ++levels;
    }
    return levels;
}

void compute_csm_cascades(const PbrCameraData& camera,
                          const PbrLightData& lights,
                          u32 shadow_resolution,
                          CsmCascadeData& out_csm) noexcept {
    const u32 count = std::clamp(
        out_csm.cascade_count == 0u ? CsmCascadeData::kMaxCascades : out_csm.cascade_count,
        1u,
        CsmCascadeData::kMaxCascades);
    out_csm.cascade_count = count;

    const f32 near_p = (std::max)(camera.near_distance(), 0.01f);
    const f32 far_p = (std::max)(camera.far_plane, near_p + 1.0f);

    // DirectionalLight.shadow_max_distance: the cascades cover [near_p, min(far_p, cap)] in the
    // proportions of the default splits (10 / 30 / 90 / 250 m). Recomputed on every call.
    const f32 cap = lights.sun.shadow_max_distance;
    const bool capped = std::isfinite(cap) && cap > 0.0f;
    if (capped) {
        // Orthographic: every depth fills the same share of the image, so the cascades split evenly.
        static_assert(CsmCascadeData::kMaxCascades == 4u);
        const std::array<f32, CsmCascadeData::kMaxCascades> kRatios =
            camera.orthographic() ? std::array<f32, 4>{0.25f, 0.5f, 0.75f, 1.0f} : std::array<f32, 4>{0.04f, 0.12f, 0.36f, 1.0f};
        const f32 range = (std::max)((std::min)(far_p, cap), near_p + 1.0f) - near_p;
        for (u32 i = 0; i < count; ++i) {
            // Fewer cascades still end at the full range.
            const f32 ratio = i + 1u == count ? 1.0f : kRatios[i];
            out_csm.split_depths[i] = near_p + range * ratio;
        }
    }

    // Validate or synthesize practical split depths within [near_p, far_p]
    bool valid_splits = true;
    for (u32 i = 0; i < count; ++i) {
        if (!std::isfinite(out_csm.split_depths[i]) ||
            out_csm.split_depths[i] <= near_p ||
            out_csm.split_depths[i] > far_p) {
            valid_splits = false;
            break;
        }
        if (i > 0 && out_csm.split_depths[i] <= out_csm.split_depths[i - 1]) {
            valid_splits = false;
            break;
        }
    }
    if (!valid_splits) {
        constexpr f32 kLambda = 0.65f;
        for (u32 i = 0; i < count; ++i) {
            const f32 p = static_cast<f32>(i + 1u) / static_cast<f32>(count);
            const f32 log_split = near_p * std::pow(far_p / near_p, p);
            const f32 lin_split = near_p + (far_p - near_p) * p;
            out_csm.split_depths[i] = kLambda * log_split + (1.0f - kLambda) * lin_split;
        }
    }

    Mat4 inv_vp = mat4_from_array(camera.inv_view_proj);
    const Mat4 vp = mat4_from_array(camera.view_proj);
    if (std::abs(glm::determinant(inv_vp)) < 1e-8f && std::abs(glm::determinant(vp)) > 1e-8f) {
        inv_vp = glm::inverse(vp);
    }

    // Reconstruct full camera frustum rays in world space (RH_ZO: z in [0, 1]; near is z = 0 for
    // standard Z and z = 1 for Reversed-Z, resolved below by the smaller cross-section).
    constexpr std::array<Vec2, 4> kNdcCorners = {
        Vec2(-1.0f, -1.0f),
        Vec2( 1.0f, -1.0f),
        Vec2( 1.0f,  1.0f),
        Vec2(-1.0f,  1.0f),
    };
    std::array<Vec3, 4> frustum_near{};
    std::array<Vec3, 4> frustum_far{};
    for (size_t i = 0; i < 4; ++i) {
        const Vec4 n_h = inv_vp * Vec4(kNdcCorners[i].x, kNdcCorners[i].y, 0.0f, 1.0f);
        const Vec4 f_h = inv_vp * Vec4(kNdcCorners[i].x, kNdcCorners[i].y, 1.0f, 1.0f);
        frustum_near[i] = Vec3(n_h) / (std::abs(n_h.w) > 1e-6f ? n_h.w : 1.0f);
        frustum_far[i] = Vec3(f_h) / (std::abs(f_h.w) > 1e-6f ? f_h.w : 1.0f);
    }
    // A parallel frustum has no smaller end: compare the distances along the view direction instead.
    const auto depth_of = [&](const Vec3& p) {
        return -(camera.view[2] * p.x + camera.view[6] * p.y + camera.view[10] * p.z);
    };
    if (camera.orthographic() ? depth_of(frustum_near[0]) > depth_of(frustum_far[0])
                              : glm::length(frustum_near[0] - frustum_near[2]) > glm::length(frustum_far[0] - frustum_far[2])) {
        std::swap(frustum_near, frustum_far); // Reversed-Z: NDC z = 0 is the far plane
    }

    const Vec3 sun_ray_dir = safe_normalize(
        Vec3(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]),
        Vec3(0.4f, -0.8f, 0.3f));
    const Vec3 light_up = (std::abs(sun_ray_dir.y) > 0.98f) ? Vec3(0.0f, 0.0f, 1.0f)
                                                            : Vec3(0.0f, 1.0f, 0.0f);
    const f32 inv_range = 1.0f / (far_p - near_p);
    const f32 res = static_cast<f32>((std::max)(shadow_resolution, 64u));

    f32 prev_split = near_p;
    for (u32 c = 0; c < count; ++c) {
        const f32 min_split = (std::min)(prev_split + 0.01f, far_p);
        const f32 clamped_split = std::clamp(out_csm.split_depths[c], min_split, far_p);
        const f32 t0 = std::clamp((prev_split - near_p) * inv_range, 0.0f, 1.0f);
        const f32 t1 = std::clamp((clamped_split - near_p) * inv_range, 0.0f, 1.0f);
        prev_split = clamped_split;

        std::array<Vec3, 8> corners{};
        Vec3 center(0.0f);
        for (size_t i = 0; i < 4; ++i) {
            corners[i] = glm::mix(frustum_near[i], frustum_far[i], t0);
            corners[i + 4] = glm::mix(frustum_near[i], frustum_far[i], t1);
            center += corners[i] + corners[i + 4];
        }
        center *= (1.0f / 8.0f);

        f32 radius = 1.0f;
        for (const auto& pt : corners) {
            radius = (std::max)(radius, glm::length(pt - center));
        }
        radius = std::ceil(radius * 16.0f) / 16.0f;

        const f32 back_dist = (std::max)(radius * 2.5f, 25.0f);
        const Vec3 eye = center - sun_ray_dir * back_dist;
        const Mat4 light_view = glm::lookAtRH(eye, center, light_up);

        // Anchor projection to a fixed world-origin shadow texel grid to prevent shimmering
        Mat4 light_proj = glm::orthoRH_ZO(
            -radius, radius, -radius, radius, 0.1f, back_dist + radius * 2.5f);
        const Mat4 raw_lvp = light_proj * light_view;
        Vec4 shadow_origin = raw_lvp * Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        shadow_origin *= (res * 0.5f);
        const Vec2 rounded_origin(std::round(shadow_origin.x), std::round(shadow_origin.y));
        const Vec2 round_offset =
            (rounded_origin - Vec2(shadow_origin.x, shadow_origin.y)) * (2.0f / res);
        light_proj[3][0] += round_offset.x;
        light_proj[3][1] += round_offset.y;

        out_csm.light_view_proj[c] = array_from_mat4(light_proj * light_view);
    }
}

u32 parse_ibl_preset_id(std::string_view preset) noexcept {
    if (preset == "sunset" || preset == "dusk" || preset == "warm" || preset == "procedural_sunset") {
        return 1u;
    }
    if (preset == "studio" || preset == "neutral" || preset == "procedural_studio") {
        return 2u;
    }
    return 0u;
}

} // namespace yr::render::pbr_detail
