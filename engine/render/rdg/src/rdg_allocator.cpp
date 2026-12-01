#include "rdg_internal.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::render::detail {

namespace {

[[nodiscard]] u32 resolve_scaled_extent(u32 base_extent,
                                        f32 scale,
                                        const std::optional<u32>& fixed_extent) noexcept {
    constexpr u32 kMaxExtent = 16384u;
    if (fixed_extent.has_value()) {
        return std::clamp(*fixed_extent, 1u, kMaxExtent);
    }
    const f64 safe_scale = std::isfinite(scale) ? std::clamp(static_cast<f64>(scale), 0.0, 64.0) : 1.0;
    const f64 scaled = std::round(static_cast<f64>(base_extent) * safe_scale);
    if (!std::isfinite(scaled) || scaled < 1.0) {
        return 1u;
    }
    if (scaled >= static_cast<f64>(kMaxExtent)) {
        return kMaxExtent;
    }
    return static_cast<u32>(scaled);
}

struct ActiveTextureItem {
    u32 resource_index = 0;
    u32 first_use = 0;
    u32 effective_last_use = 0;
    RdgTextureKey key;
};

struct TransientPoolSlot {
    RdgTextureKey key;
    rhi::TextureHandle handle{};
    u32 last_use = 0;
};

} // namespace

void release_owned_textures(RdgState& impl, rhi::IRhiDevice& device) noexcept {
    for (auto* list : {&impl.owned_gpu_textures, &impl.texture_pool}) {
        for (const auto& tex : *list) {
            if (tex.handle.is_valid()) {
                device.destroy_texture(tex.handle);
            }
        }
        list->clear();
    }
    impl.compiled_textures.clear();
    impl.active_pass_indices.clear();
    impl.compiled = false;
    impl.compiled_width = 0;
    impl.compiled_height = 0;
}

Result<AllocationStats> allocate_and_alias_textures(
    RdgState& impl,
    rhi::IRhiDevice& device,
    u32 width,
    u32 height,
    const std::vector<u32>& active_order,
    const std::vector<ResolvedPassAccess>& pass_access,
    StringMap<rhi::TextureHandle>& out_compiled_textures,
    std::vector<OwnedTexture>& out_owned_textures) {
    const u32 resource_count = static_cast<u32>(impl.resources.size());
    const u32 active_count = static_cast<u32>(active_order.size());

    // 1. Compute active resource lifetimes and usage flags across active execution order
    std::vector<bool> res_used(resource_count, false);
    std::vector<u32> res_first_use(resource_count, active_count);
    std::vector<u32> res_last_use(resource_count, 0u);
    std::vector<bool> res_written_graphics(resource_count, false);
    std::vector<bool> res_written_compute_or_rt(resource_count, false);

    for (u32 step = 0; step < active_count; ++step) {
        const u32 p = active_order[step];
        const auto pass_type = impl.passes[p].desc.type;
        const auto& access = pass_access[p];

        for (const u32 r : access.reads) {
            res_used[r] = true;
            res_first_use[r] = std::min(res_first_use[r], step);
            res_last_use[r] = std::max(res_last_use[r], step);
        }
        for (const u32 r : access.writes) {
            res_used[r] = true;
            res_first_use[r] = std::min(res_first_use[r], step);
            res_last_use[r] = std::max(res_last_use[r], step);
            if (pass_type == RdgPassType::Graphics) {
                res_written_graphics[r] = true;
            } else if (pass_type == RdgPassType::Compute || pass_type == RdgPassType::Raytrace) {
                res_written_compute_or_rt[r] = true;
            }
        }
    }

    // 2. Build compatibility keys and sort active internal textures by lifetime
    std::vector<ActiveTextureItem> items;
    items.reserve(resource_count);
    for (u32 r = 0; r < resource_count; ++r) {
        const auto& entry = impl.resources[r];
        if (!res_used[r] || entry.is_external || entry.desc.kind == RdgResourceKind::Buffer) {
            continue;
        }

        const rhi::Format fmt = parse_rhi_format(entry.desc.format);
        if (fmt == rhi::Format::Unknown) {
            return make_error(ErrorCode::InvalidArgument,
                              "Unsupported texture format during RDG compile: " +
                                  entry.desc.format,
                              entry.desc.name);
        }

        const u32 tex_width = resolve_scaled_extent(width, entry.desc.scale, entry.desc.fixed_width);
        const u32 tex_height =
            resolve_scaled_extent(height, entry.desc.scale, entry.desc.fixed_height);
        const u32 tex_depth =
            (entry.desc.kind == RdgResourceKind::Texture3D) ? entry.desc.depth.value_or(1u) : 1u;
        const u32 tex_mips = entry.desc.mip_levels.value_or(1u);
        u32 tex_array_size = 1u;
        if (entry.desc.kind == RdgResourceKind::TextureCube) {
            tex_array_size = entry.desc.array_size.value_or(6u);
        } else if (entry.desc.kind == RdgResourceKind::Texture2DArray) {
            tex_array_size = entry.desc.array_size.value_or(1u);
        }

        const bool depth_fmt = is_depth_format(fmt);
        bool use_rt = false;
        bool use_uav = false;
        if (depth_fmt) {
            use_rt = entry.desc.render_target.value_or(true);
            use_uav = false;
        } else {
            const bool default_rt =
                res_written_graphics[r] ||
                (!res_written_compute_or_rt[r] && entry.desc.kind != RdgResourceKind::Texture3D);
            const bool default_uav =
                !is_srgb_format(fmt) &&
                (res_written_compute_or_rt[r] || entry.desc.kind == RdgResourceKind::Texture3D);
            use_rt = entry.desc.render_target.value_or(default_rt);
            use_uav = entry.desc.uav.value_or(default_uav);
        }

        // Outputs and AOVs must remain intact until after execute() finishes
        const bool preserve_after_frame = entry.explicit_output || has_aov(entry.desc);
        const u32 eff_last = preserve_after_frame ? active_count : res_last_use[r];

        items.push_back(ActiveTextureItem{
            .resource_index = r,
            .first_use = res_first_use[r],
            .effective_last_use = eff_last,
            .key =
                RdgTextureKey{
                    .kind = entry.desc.kind,
                    .format = fmt,
                    .width = tex_width,
                    .height = tex_height,
                    .depth = tex_depth,
                    .mip_levels = tex_mips,
                    .array_size = tex_array_size,
                    .uav = use_uav,
                    .render_target = use_rt,
                },
        });
    }

    std::sort(items.begin(), items.end(), [](const ActiveTextureItem& a, const ActiveTextureItem& b) {
        if (a.first_use != b.first_use) {
            return a.first_use < b.first_use;
        }
        if (a.effective_last_use != b.effective_last_use) {
            return a.effective_last_use < b.effective_last_use;
        }
        return a.resource_index < b.resource_index;
    });

    // 3. Return last compile's textures to the cross-frame pool instead of destroying them.
    //    Reusing them is safe with frames in flight: later GPU writes are queue-ordered after
    //    earlier reads, and NVRHI emits the barriers. A base-extent change (window resize)
    //    flushes the pool so stale sizes never pile up.
    if (impl.pool_width != width || impl.pool_height != height) {
        release_owned_textures(impl, device);
        impl.pool_width = width;
        impl.pool_height = height;
    } else {
        for (auto& tex : impl.owned_gpu_textures) {
            tex.idle_compiles = 0;
            impl.texture_pool.push_back(tex);
        }
        impl.owned_gpu_textures.clear();
    }
    impl.compiled_textures.clear();
    impl.active_pass_indices.clear();
    impl.compiled = false;

    out_compiled_textures.clear();
    out_compiled_textures.reserve(resource_count);
    for (const auto& entry : impl.resources) {
        if (entry.is_external && entry.external_handle.is_valid()) {
            out_compiled_textures.emplace(entry.desc.name, entry.external_handle);
        }
    }

    out_owned_textures.clear();
    std::vector<TransientPoolSlot> transient_pool;
    AllocationStats alloc_stats{};

    for (const auto& item : items) {
        const auto& entry = impl.resources[item.resource_index];

        if (entry.desc.transient) {
            bool reused = false;
            for (auto& slot : transient_pool) {
                if (slot.key == item.key && slot.last_use < item.first_use) {
                    out_compiled_textures.emplace(entry.desc.name, slot.handle);
                    slot.last_use = item.effective_last_use;
                    ++alloc_stats.aliased_reuses;
                    reused = true;
                    break;
                }
            }
            if (reused) {
                continue;
            }
        }

        // Cross-frame reuse: a free physical texture with the identical key from the pool.
        if (const auto pooled = std::ranges::find_if(
                impl.texture_pool, [&](const OwnedTexture& t) { return t.key == item.key; });
            pooled != impl.texture_pool.end()) {
            const rhi::TextureHandle handle = pooled->handle;
            impl.texture_pool.erase(pooled);
            out_owned_textures.push_back(OwnedTexture{.handle = handle, .key = item.key});
            out_compiled_textures.emplace(entry.desc.name, handle);
            ++alloc_stats.allocated_textures;
            ++alloc_stats.pooled_reuses;
            if (entry.desc.transient) {
                transient_pool.push_back(TransientPoolSlot{
                    .key = item.key, .handle = handle, .last_use = item.effective_last_use});
            }
            continue;
        }

        const rhi::TextureDesc tex_desc{
            .width = item.key.width,
            .height = item.key.height,
            .depth = item.key.depth,
            .mip_levels = item.key.mip_levels,
            .format = item.key.format,
            .render_target = item.key.render_target,
            .uav = item.key.uav,
            .debug_name = entry.desc.name,
            .array_size = item.key.array_size,
            .is_cubemap = (item.key.kind == RdgResourceKind::TextureCube),
        };

        auto create_res = device.create_texture(tex_desc);
        if (!create_res) {
            for (const auto& t : out_owned_textures) {
                device.destroy_texture(t.handle);
            }
            out_owned_textures.clear();
            out_compiled_textures.clear();
            return std::unexpected(create_res.error());
        }

        const rhi::TextureHandle handle = *create_res;
        out_owned_textures.push_back(OwnedTexture{.handle = handle, .key = item.key});
        out_compiled_textures.emplace(entry.desc.name, handle);
        ++alloc_stats.allocated_textures;

        if (entry.desc.transient) {
            transient_pool.push_back(TransientPoolSlot{
                .key = item.key,
                .handle = handle,
                .last_use = item.effective_last_use,
            });
        }
    }

    // Age the textures nobody took this compile; drop those unused for a few compiles
    // (graph shape changed, an AOV was turned off, ...).
    constexpr u32 kMaxIdleCompiles = 3;
    std::erase_if(impl.texture_pool, [&](OwnedTexture& t) {
        if (++t.idle_compiles <= kMaxIdleCompiles) {
            return false;
        }
        device.destroy_texture(t.handle);
        return true;
    });

    return alloc_stats;
}

} // namespace yr::render::detail
