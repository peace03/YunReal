#include "rdg_internal.hpp"

#include <algorithm>
#include <functional>
#include <queue>
#include <string>
#include <vector>

namespace yr::render::detail {

namespace {

void add_unique_edge(std::vector<std::vector<u32>>& adj,
                     std::vector<u32>& in_degree,
                     u32 from,
                     u32 to) {
    if (from == to) {
        return;
    }
    auto& neighbors = adj[from];
    if (std::find(neighbors.begin(), neighbors.end(), to) == neighbors.end()) {
        neighbors.push_back(to);
        ++in_degree[to];
    }
}

void add_unique_rev_edge(std::vector<std::vector<u32>>& rev_adj, u32 from, u32 to) {
    if (from == to) {
        return;
    }
    auto& preds = rev_adj[to];
    if (std::find(preds.begin(), preds.end(), from) == preds.end()) {
        preds.push_back(from);
    }
}

} // namespace

Result<void> compile_graph(RdgState& impl,
                           rhi::IRhiDevice& device,
                           u32 width,
                           u32 height) {
    if (width == 0 || height == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "RenderGraph compile dimensions must be non-zero.");
    }

    const u32 pass_count = static_cast<u32>(impl.passes.size());
    const u32 resource_count = static_cast<u32>(impl.resources.size());

    // 1. Resolve and validate all pass resource references
    std::vector<ResolvedPassAccess> pass_access(pass_count);
    for (u32 p = 0; p < pass_count; ++p) {
        const auto& pass = impl.passes[p].desc;
        auto& access = pass_access[p];

        access.reads.reserve(pass.reads.size());
        for (const auto& name : pass.reads) {
            const auto it = impl.resource_indices.find(name);
            if (it == impl.resource_indices.end()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "RDG pass '" + pass.name + "' reads undeclared resource '" +
                                      name + "'.",
                                  name);
            }
            if (std::find(access.reads.begin(), access.reads.end(), it->second) ==
                access.reads.end()) {
                access.reads.push_back(it->second);
            }
        }

        access.writes.reserve(pass.writes.size());
        for (const auto& name : pass.writes) {
            const auto it = impl.resource_indices.find(name);
            if (it == impl.resource_indices.end()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "RDG pass '" + pass.name + "' writes undeclared resource '" +
                                      name + "'.",
                                  name);
            }
            if (std::find(access.writes.begin(), access.writes.end(), it->second) ==
                access.writes.end()) {
                access.writes.push_back(it->second);
            }
        }
    }

    // 2. Build dependency graph (RAW, WAW, WAR) across enabled passes
    std::vector<std::vector<u32>> adj(pass_count);
    std::vector<std::vector<u32>> data_rev_adj(pass_count);
    std::vector<u32> in_degree(pass_count, 0u);

    for (u32 r = 0; r < resource_count; ++r) {
        std::vector<u32> writers;
        std::vector<u32> read_only_readers;

        for (u32 p = 0; p < pass_count; ++p) {
            if (!impl.passes[p].desc.enabled) {
                continue;
            }
            const auto& access = pass_access[p];
            const bool writes_r =
                std::find(access.writes.begin(), access.writes.end(), r) != access.writes.end();
            const bool reads_r =
                std::find(access.reads.begin(), access.reads.end(), r) != access.reads.end();
            if (writes_r) {
                writers.push_back(p);
            } else if (reads_r) {
                read_only_readers.push_back(p);
            }
        }

        if (writers.empty()) {
            continue;
        }

        if (writers.size() == 1) {
            const u32 writer = writers[0];
            for (const u32 reader : read_only_readers) {
                add_unique_edge(adj, in_degree, writer, reader);
                add_unique_rev_edge(data_rev_adj, writer, reader);
            }
        } else {
            for (std::size_t i = 0; i + 1 < writers.size(); ++i) {
                add_unique_edge(adj, in_degree, writers[i], writers[i + 1]);
                add_unique_rev_edge(data_rev_adj, writers[i], writers[i + 1]);
            }
            for (const u32 reader : read_only_readers) {
                std::size_t prev_writer_idx = writers.size();
                for (std::size_t i = 0; i < writers.size(); ++i) {
                    if (writers[i] < reader) {
                        prev_writer_idx = i;
                    } else {
                        break;
                    }
                }
                if (prev_writer_idx < writers.size()) {
                    add_unique_edge(adj, in_degree, writers[prev_writer_idx], reader);
                    add_unique_rev_edge(data_rev_adj, writers[prev_writer_idx], reader);
                    if (prev_writer_idx + 1 < writers.size()) {
                        // WAR ordering constraint (anti-dependency only, not liveness propagation)
                        add_unique_edge(adj, in_degree, reader, writers[prev_writer_idx + 1]);
                    }
                } else {
                    add_unique_edge(adj, in_degree, writers.back(), reader);
                    add_unique_rev_edge(data_rev_adj, writers.back(), reader);
                }
            }
        }
    }

    // 3. Deterministic Kahn's topological sort (declaration order priority)
    std::priority_queue<u32, std::vector<u32>, std::greater<u32>> ready;
    u32 enabled_count = 0;
    for (u32 p = 0; p < pass_count; ++p) {
        if (!impl.passes[p].desc.enabled) {
            continue;
        }
        ++enabled_count;
        if (in_degree[p] == 0) {
            ready.push(p);
        }
    }

    std::vector<u32> topo_order;
    topo_order.reserve(enabled_count);
    while (!ready.empty()) {
        const u32 u = ready.top();
        ready.pop();
        topo_order.push_back(u);
        for (const u32 v : adj[u]) {
            if (--in_degree[v] == 0) {
                ready.push(v);
            }
        }
    }

    if (topo_order.size() != enabled_count) {
        std::string cycle_passes;
        for (u32 p = 0; p < pass_count; ++p) {
            if (impl.passes[p].desc.enabled && in_degree[p] > 0) {
                if (!cycle_passes.empty()) {
                    cycle_passes += ", ";
                }
                cycle_passes += impl.passes[p].desc.name;
            }
        }
        return make_error(ErrorCode::InvalidArgument,
                          "RenderGraph contains a dependency cycle involving passes: " +
                              cycle_passes,
                          cycle_passes);
    }

    // 4. Dead-pass culling via backward reachability from root outputs
    std::vector<bool> is_root_resource(resource_count, false);
    for (u32 r = 0; r < resource_count; ++r) {
        const auto& res = impl.resources[r];
        if (res.explicit_output || has_aov(res.desc) || res.is_external) {
            is_root_resource[r] = true;
        }
    }

    std::vector<bool> pass_live(pass_count, false);
    std::queue<u32> live_queue;
    for (u32 p = 0; p < pass_count; ++p) {
        if (!impl.passes[p].desc.enabled) {
            continue;
        }
        for (const u32 r : pass_access[p].writes) {
            if (is_root_resource[r]) {
                pass_live[p] = true;
                live_queue.push(p);
                break;
            }
        }
    }

    while (!live_queue.empty()) {
        const u32 curr = live_queue.front();
        live_queue.pop();
        for (const u32 pred : data_rev_adj[curr]) {
            if (!pass_live[pred]) {
                pass_live[pred] = true;
                live_queue.push(pred);
            }
        }
    }

    std::vector<u32> active_order;
    active_order.reserve(topo_order.size());
    for (const u32 p : topo_order) {
        if (pass_live[p]) {
            active_order.push_back(p);
        }
    }

    // 5. Allocate and alias transient GPU textures
    StringMap<rhi::TextureHandle> new_compiled_textures;
    std::vector<OwnedTexture> new_owned_textures;
    auto alloc_res = allocate_and_alias_textures(impl,
                                                 device,
                                                 width,
                                                 height,
                                                 active_order,
                                                 pass_access,
                                                 new_compiled_textures,
                                                 new_owned_textures);
    if (!alloc_res) {
        return std::unexpected(alloc_res.error());
    }

    // 6. Commit compiled state and statistics
    const u32 active_count = static_cast<u32>(active_order.size());
    RdgCompiledStats stats{};
    stats.total_passes = pass_count;
    stats.active_passes = active_count;
    stats.culled_passes = pass_count - active_count;
    stats.total_resources = resource_count;
    stats.allocated_textures = alloc_res->allocated_textures;
    stats.aliased_reuses = alloc_res->aliased_reuses;
    stats.pooled_reuses = alloc_res->pooled_reuses;
    stats.execution_order.reserve(active_count);
    for (const u32 p : active_order) {
        stats.execution_order.push_back(impl.passes[p].desc.name);
    }

    impl.compiled = true;
    impl.compiled_width = width;
    impl.compiled_height = height;
    impl.active_pass_indices = std::move(active_order);
    impl.compiled_textures = std::move(new_compiled_textures);
    impl.owned_gpu_textures = std::move(new_owned_textures);
    impl.stats = std::move(stats);
    return {};
}

} // namespace yr::render::detail
