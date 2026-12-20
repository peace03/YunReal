#include "rt_gi_internal.hpp"

#include <algorithm>
#include <set>

namespace yr::render {

namespace {

struct InstanceGpu {
    std::array<f32, 4> albedo;
    std::array<f32, 4> emissive;
    std::array<f32, 4> params;
};

} // namespace

Result<void> RtGiPipeline::build_acceleration_structures(rhi::IRhiDevice&, rhi::IRhiCommandList&,
                                                         std::span<const PbrDrawItem>) {
    // PbrDrawItem carries no vertex count/stride, which BLAS creation requires.
    return make_error(ErrorCode::UnsupportedFeature,
                      "PbrDrawItem lacks vertex_count; use the RtDrawItem overload.");
}

Result<void> RtGiPipeline::build_acceleration_structures(rhi::IRhiDevice& device,
                                                         rhi::IRhiCommandList& cmd_list,
                                                         std::span<const RtDrawItem> draws) {
    auto& s = *impl_;
    if (!s.stats.ray_query_supported) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }
    if (!s.initialized) {
        return make_error(ErrorCode::InvalidArgument, "RtGiPipeline is not initialized.");
    }
    if (draws.empty()) {
        return make_error(ErrorCode::InvalidArgument, "build_acceleration_structures needs draws.");
    }

    std::vector<rhi::TlasInstanceDesc> instances;
    std::vector<InstanceGpu> gpu_instances;
    instances.reserve(draws.size());
    gpu_instances.reserve(draws.size());

    constexpr u64 kBlasEvictAfterTicks = 600;
    s.release_retired_accels(device, false);
    const u64 tick = ++s.blas_tick;
    std::set<RtBlasKey> recorded_this_call;

    for (const auto& d : draws) {
        if (!d.vertex_buffer.is_valid() || !d.index_buffer.is_valid() || d.vertex_count == 0 ||
            d.index_count == 0 || d.vertex_stride_bytes < 12) {
            return make_error(ErrorCode::InvalidArgument, "Invalid RtDrawItem geometry.");
        }
        const RtBlasKey key{d.vertex_buffer.index, d.vertex_buffer.generation,
                            d.index_buffer.index, d.index_buffer.generation};
        auto it = s.blas_cache.find(key);
        const bool deforming = d.update != RtGeometryUpdate::Static;
        if (it == s.blas_cache.end()) {
            // Static geometry is built once per mesh; deforming geometry (item 202) refits or
            // rebuilds below every call.
            auto blas = device.create_bottom_level_as(
                {.geometries = {{.vertex_buffer = d.vertex_buffer,
                                 .vertex_stride_bytes = d.vertex_stride_bytes,
                                 .vertex_count = d.vertex_count,
                                 .index_buffer = d.index_buffer,
                                 .index_count = d.index_count}},
                 .prefer_fast_trace = !deforming,
                 .allow_update = d.update == RtGeometryUpdate::Refit,
                 .debug_name = deforming ? "rt_gi_blas_deform" : "rt_gi_blas"});
            if (!blas) {
                return std::unexpected(blas.error());
            }
            it = s.blas_cache
                     .emplace(key, Impl::BlasEntry{.blas = *blas,
                                                   .allow_update = d.update == RtGeometryUpdate::Refit,
                                                   .deform = deforming})
                     .first;
        }
        auto& entry = it->second;
        entry.last_used_tick = tick;
        // Not yet known-built: (re)record the build. If this list is discarded the epoch
        // never advances, so the next call records it again instead of trusting an unbuilt BLAS.
        // Item 207: a deforming BLAS (also on its URO-skipped, Static frames) is known-built once a
        // submission followed the list that recorded its build (queue order runs that build before
        // any later refit); waiting for GPU completion instead rebuilt it in full on every frame
        // that saw no newly completed submission.
        const u64 done = device.completed_submission_count();
        const bool known_built =
            entry.built_epoch != 0 &&
            (done >= entry.built_epoch || (entry.deform && device.last_submission_id() > entry.build_recorded_before));
        if (!known_built) {
            if (recorded_this_call.insert(key).second) {
                cmd_list.build_bottom_level_as(entry.blas);
                ++s.stats.blas_builds;
            }
            entry.built_epoch = done + 1;
            entry.build_recorded_before = device.last_submission_id();
        } else if (deforming && recorded_this_call.insert(key).second) {
            // Known-built: refit in place (or rebuild for the comparison mode).
            if (d.update == RtGeometryUpdate::Refit && entry.allow_update) {
                cmd_list.update_bottom_level_as(entry.blas);
                ++s.stats.blas_refits;
            } else {
                cmd_list.build_bottom_level_as(entry.blas);
                ++s.stats.blas_builds;
            }
        }

        rhi::TlasInstanceDesc inst{.blas = entry.blas,
                                   .instance_id = static_cast<u32>(instances.size())};
        // Column-major 4x4 -> row-major 3x4.
        for (u32 r = 0; r < 3; ++r) {
            for (u32 c = 0; c < 4; ++c) {
                inst.transform[r * 4 + c] = d.model_matrix[c * 4 + r];
            }
        }
        instances.push_back(inst);
        gpu_instances.push_back({.albedo = d.base_color,
                                 .emissive = {d.emissive[0], d.emissive[1], d.emissive[2], 0.0f},
                                 .params = {d.roughness, d.metallic, 0.0f, 0.0f}});
    }

    // Evict BLAS unused for a long time (stale meshes would otherwise leak VRAM forever).
    // ECR-R01: this runs inside the frame's recording, where a wait_idle used to advance the
    // completed epoch and let the upload arenas recycle this frame's constants (device lost
    // ~600 frames after a scene dropped a mesh). Retire instead: TLAS of frames in flight may
    // still reference the BLAS, so it is destroyed once those frames completed.
    for (auto e = s.blas_cache.begin(); e != s.blas_cache.end();) {
        if (tick - e->second.last_used_tick > kBlasEvictAfterTicks) {
            s.retire_accel(device, e->second.blas);
            e = s.blas_cache.erase(e);
        } else {
            ++e;
        }
    }

    const u32 count = static_cast<u32>(instances.size());
    if (!s.tlas.is_valid() || count > s.tlas_capacity) {
        if (s.tlas.is_valid()) {
            s.retire_accel(device, s.tlas); // bound by frames in flight
        }
        s.tlas = {};
        const u32 cap = (std::max)(count, s.tlas_capacity * 2u);
        auto tlas = device.create_top_level_as({.max_instances = cap, .debug_name = "rt_gi_tlas"});
        if (!tlas) {
            return std::unexpected(tlas.error());
        }
        s.tlas = *tlas;
        s.tlas_capacity = cap;
    }
    cmd_list.build_top_level_as(s.tlas, instances);

    auto slice = s.ssbo_arena.upload(
        device, std::span<const u8>(reinterpret_cast<const u8*>(gpu_instances.data()),
                                    gpu_instances.size() * sizeof(InstanceGpu)));
    if (!slice) {
        return std::unexpected(slice.error());
    }
    s.instance_slice = *slice;
    s.stats.blas_count = static_cast<u32>(s.blas_cache.size());
    s.stats.tlas_instance_count = count;
    return {};
}

void RtGiPipeline::Impl::retire_accel(rhi::IRhiDevice& device, rhi::AccelStructHandle as) {
    if (!as.is_valid()) return;
    // The completed epoch advances once per completed user submission; at most
    // kMaxFramesInFlight earlier lists can still be running when this one records.
    constexpr u64 kMaxFramesInFlight = 8;
    retired_accels.push_back({.as = as, .ready_epoch = device.completed_submission_count() + kMaxFramesInFlight + 1});
}

void RtGiPipeline::Impl::release_retired_accels(rhi::IRhiDevice& device, bool all) {
    const u64 epoch = device.completed_submission_count();
    std::erase_if(retired_accels, [&](const RetiredAccel& r) {
        if (!all && epoch < r.ready_epoch) return false;
        device.destroy_accel_struct(r.as);
        return true;
    });
}

} // namespace yr::render
