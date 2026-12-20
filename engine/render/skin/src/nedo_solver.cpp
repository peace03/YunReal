// Item 204 (Phase D1-b) experiment: NeDO learned optimizer on Vulkan compute (nedo_solver.hpp,
// shaders/skin/nedo_solver.slang). Bench only, never created by the runtime.

#include "yunreal/render/nedo_solver.hpp"

#include "character_skinning_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cmath>
#include <cstring>

namespace yr::render {

namespace {

constexpr u32 kWidth = 96;
constexpr u32 kHidden = 384;
constexpr u32 kNodesPerGroup = 8;
constexpr u32 kBindings = 20;

struct ConstantsGpu {
    std::array<u32, 4> counts;
    std::array<f32, 4> phys;
    std::array<f32, 4> lame;
    std::array<std::array<u32, 4>, 6> woff;
};

struct NodeGpu {
    std::array<u32, 4> info;
    std::array<u32, 4> graph;
    std::array<f32, 4> mass;
};

struct TetRestGpu {
    std::array<f32, 4> c0, c1, c2, v;
};

constexpr std::array<const char*, 4> kEntries{"cs_nedo_begin", "cs_nedo_grad", "cs_nedo_encode", "cs_nedo_block"};

} // namespace

std::array<u32, 24> nedo_weight_offsets() noexcept {
    const std::array<u32, 24> sizes{kWidth * 9, kWidth, kWidth * kWidth, kWidth,               // input encoder
                                    kWidth, kWidth, kWidth * kWidth, kWidth,                   // norm1, projection
                                    kWidth, kWidth, kHidden * kWidth, kHidden,                 // norm2, mlp.0
                                    kWidth * kHidden, kWidth, kWidth, kWidth,                  // mlp.2, output_norm
                                    kWidth * kWidth, kWidth, 3 * kWidth, 3,                    // direction head
                                    kWidth * kWidth, kWidth, 3 * kWidth, 3};                   // scale head
    std::array<u32, 24> off{};
    u32 acc = 0;
    for (usize i = 0; i < sizes.size(); ++i) {
        off[i] = acc;
        acc += sizes[i];
    }
    return off;
}

struct NedoSolver::Impl {
    rhi::IRhiDevice* device = nullptr;
    std::array<rhi::ShaderHandle, 4> shaders{};
    std::array<rhi::ComputePipelineHandle, 4> psos{};
    rhi::BufferHandle weights;
    std::vector<NedoRegionDesc> regions;
    std::vector<u32> node_base, tet_base;
    u32 nodes = 0, tets = 0;
    bool finalized = false;
    // static
    rhi::BufferHandle node_buf, inc_buf, nbr_buf, tet_buf, region_buf;
    // per frame
    rhi::BufferHandle target_buf, tvel_buf, trest_buf, caps_buf;
    // state
    rhi::BufferHandle x_buf, v_buf, y_buf, inert_buf, raw_buf, hist_buf, rstat_buf, act_buf, dir_buf;
    std::array<rhi::BufferHandle, 3> ubo{};
    std::vector<rhi::BufferHandle*> all() {
        return {&weights, &node_buf, &inc_buf, &nbr_buf, &tet_buf, &region_buf, &target_buf, &tvel_buf, &trest_buf,
                &caps_buf, &x_buf, &v_buf, &y_buf, &inert_buf, &raw_buf, &hist_buf, &rstat_buf, &act_buf, &dir_buf,
                &ubo[0], &ubo[1], &ubo[2]};
    }
    Result<rhi::BufferHandle> make(u64 bytes, const char* name, bool uniform = false) {
        return device->create_buffer({.size_bytes = (std::max)(bytes, u64{16}), .uniform_buffer = uniform,
                                      .storage_buffer = !uniform, .debug_name = name});
    }
    template <class T>
    Result<void> put(rhi::BufferHandle b, std::span<const T> data, u64 offset = 0) {
        return device->upload_buffer(b, skin_detail::bytes_of(data), offset);
    }
};

NedoSolver::NedoSolver() : impl_(std::make_unique<Impl>()) {}
NedoSolver::~NedoSolver() { destroy(); }

Result<void> NedoSolver::initialize(rhi::IRhiDevice& device, std::span<const f32> weights, const std::string& shader_dir) {
    destroy();
    if (weights.size() != kNedoWeightCount) return make_error(ErrorCode::InvalidArgument, "NeDO weight blob has the wrong size.");
    Impl& s = *impl_;
    s.device = &device;
    auto path = skin_detail::locate_shader(shader_dir, "nedo_solver.slang");
    if (!path) return std::unexpected(path.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    std::vector<rhi::ResourceBindingDesc> bindings;
    for (u32 b = 0; b < kBindings; ++b) {
        bindings.push_back({.binding = b, .kind = b == 0 ? rhi::BindingKind::ConstantBuffer
                                               : b <= 10 ? rhi::BindingKind::StorageBufferSrv
                                                         : rhi::BindingKind::StorageBufferUav});
    }
    for (usize e = 0; e < kEntries.size(); ++e) {
        auto c = (*compiler)->compile({.source_path = skin_detail::utf8(*path), .entry_point = kEntries[e],
                                       .include_dirs = {skin_detail::utf8(path->parent_path())}});
        if (!c) return std::unexpected(c.error());
        auto sh = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = std::move(c->bytecode),
                                        .entry_point = "main", .debug_name = kEntries[e]});
        if (!sh) return std::unexpected(sh.error());
        s.shaders[e] = *sh;
        auto p = device.create_compute_pipeline({.compute_shader = *sh, .bindings = bindings, .debug_name = kEntries[e]});
        if (!p) return std::unexpected(p.error());
        s.psos[e] = *p;
    }
    // Linear matrices go to the GPU transposed ([in][out]) so the threads of a group (one output
    // each) read consecutive floats.
    std::vector<f32> gpu_w(weights.begin(), weights.end());
    const auto off = nedo_weight_offsets();
    constexpr std::array<std::array<u32, 3>, 9> kMatrices{{{0, kWidth, 9}, {2, kWidth, kWidth}, {6, kWidth, kWidth},
                                                           {10, kHidden, kWidth}, {12, kWidth, kHidden}, {16, kWidth, kWidth},
                                                           {18, 3, kWidth}, {20, kWidth, kWidth}, {22, 3, kWidth}}};
    for (const auto& [slot, rows, cols] : kMatrices) {
        for (u32 r = 0; r < rows; ++r) {
            for (u32 k = 0; k < cols; ++k) gpu_w[off[slot] + k * rows + r] = weights[off[slot] + r * cols + k];
        }
    }
    auto w = s.make(weights.size_bytes(), "nedo_weights");
    if (!w) return std::unexpected(w.error());
    s.weights = *w;
    return s.put(s.weights, std::span<const f32>(gpu_w));
}

Result<u32> NedoSolver::add_region(const NedoRegionDesc& d) {
    Impl& s = *impl_;
    if (!s.device || s.finalized) return make_error(ErrorCode::InvalidArgument, "NedoSolver: add regions after initialize, before finalize.");
    const usize n = d.rest.size();
    if (n == 0 || d.pinned.size() != n || d.mass.size() != n || d.tets.empty()) {
        return make_error(ErrorCode::InvalidArgument, "NeDO region sizes disagree.");
    }
    s.node_base.push_back(s.nodes);
    s.tet_base.push_back(s.tets);
    s.nodes += static_cast<u32>(n);
    s.tets += static_cast<u32>(d.tets.size());
    s.regions.push_back(d);
    return static_cast<u32>(s.regions.size() - 1u);
}

Result<void> NedoSolver::finalize() {
    Impl& s = *impl_;
    if (!s.device || s.regions.empty()) return make_error(ErrorCode::InvalidArgument, "NedoSolver has no region.");
    std::vector<NodeGpu> nodes(s.nodes);
    std::vector<std::array<u32, 2>> inc;
    std::vector<u32> nbr;
    std::vector<std::array<u32, 4>> tets;
    std::vector<std::array<u32, 4>> region_info;
    std::vector<std::array<f32, 4>> rest;
    for (usize r = 0; r < s.regions.size(); ++r) {
        const NedoRegionDesc& d = s.regions[r];
        const u32 nb = s.node_base[r], tb = s.tet_base[r];
        region_info.push_back({nb, static_cast<u32>(d.rest.size()), 0u, 0u});
        std::vector<std::vector<std::array<u32, 2>>> per(d.rest.size());
        for (usize t = 0; t < d.tets.size(); ++t) {
            tets.push_back({d.tets[t][0] + nb, d.tets[t][1] + nb, d.tets[t][2] + nb, d.tets[t][3] + nb});
            for (u32 c = 0; c < 4; ++c) per[d.tets[t][c]].push_back({tb + static_cast<u32>(t), c});
        }
        std::vector<std::vector<u32>> adj(d.rest.size());
        for (const auto& e : d.edges) {
            adj[e[0]].push_back(e[1] + nb);
            adj[e[1]].push_back(e[0] + nb);
        }
        for (usize i = 0; i < d.rest.size(); ++i) {
            NodeGpu& g = nodes[nb + i];
            g.info = {static_cast<u32>(r), d.pinned[i] ? 1u : 0u, static_cast<u32>(inc.size()), static_cast<u32>(per[i].size())};
            inc.insert(inc.end(), per[i].begin(), per[i].end());
            adj[i].push_back(nb + static_cast<u32>(i)); // self loop (solver.py graph)
            g.graph = {static_cast<u32>(nbr.size()), static_cast<u32>(adj[i].size()), 0u, 0u};
            nbr.insert(nbr.end(), adj[i].begin(), adj[i].end());
            g.mass = {d.mass[i], 0.0f, 0.0f, 0.0f};
            rest.push_back({d.rest[i].x, d.rest[i].y, d.rest[i].z, 0.0f});
        }
    }
    const auto mk = [&](rhi::BufferHandle& b, u64 bytes, const char* name) -> Result<void> {
        auto r = s.make(bytes, name);
        if (!r) return std::unexpected(r.error());
        b = *r;
        return {};
    };
    const u64 n = s.nodes, t = s.tets, rc = s.regions.size();
    for (auto [b, bytes, name] : std::initializer_list<std::tuple<rhi::BufferHandle*, u64, const char*>>{
             {&s.node_buf, n * sizeof(NodeGpu), "nedo_node"}, {&s.inc_buf, inc.size() * 8u, "nedo_inc"},
             {&s.nbr_buf, nbr.size() * 4u, "nedo_nbr"}, {&s.tet_buf, t * 16u, "nedo_tet"},
             {&s.region_buf, rc * 16u, "nedo_region"}, {&s.target_buf, n * 16u, "nedo_target"},
             {&s.tvel_buf, n * 16u, "nedo_tvel"}, {&s.trest_buf, t * sizeof(TetRestGpu), "nedo_trest"},
             {&s.caps_buf, rc * 32u, "nedo_caps"}, {&s.x_buf, n * 16u, "nedo_x"}, {&s.v_buf, n * 16u, "nedo_v"},
             {&s.y_buf, n * 16u, "nedo_y"}, {&s.inert_buf, n * 16u, "nedo_inert"}, {&s.raw_buf, n * 16u, "nedo_raw"},
             {&s.hist_buf, n * 32u, "nedo_hist"}, {&s.rstat_buf, rc * 32u, "nedo_rstat"},
             {&s.act_buf, n * 3u * kWidth * 4u, "nedo_act"}, {&s.dir_buf, n * 16u, "nedo_dir"}}) {
        if (auto r = mk(*b, bytes, name); !r) return r;
    }
    for (auto& u : s.ubo) {
        auto r = s.make(sizeof(ConstantsGpu), "nedo_constants", true);
        if (!r) return std::unexpected(r.error());
        u = *r;
    }
    const std::vector<std::array<f32, 4>> zeros(n * 2u, {0.0f, 0.0f, 0.0f, 0.0f});
    std::vector<std::array<f32, 4>> rstat(rc * 2u, {0.0f, 0.0f, 0.0f, 0.0f});
    for (usize r = 0; r < rc; ++r) rstat[r * 2u + 1u] = {std::log(1e-4f), std::log(1e-4f), std::log(1e-4f), 0.0f}; // initial_scale
    for (auto res : {s.put(s.node_buf, std::span<const NodeGpu>(nodes)), s.put(s.inc_buf, std::span<const std::array<u32, 2>>(inc)),
                     s.put(s.nbr_buf, std::span<const u32>(nbr)), s.put(s.tet_buf, std::span<const std::array<u32, 4>>(tets)),
                     s.put(s.region_buf, std::span<const std::array<u32, 4>>(region_info)),
                     s.put(s.x_buf, std::span<const std::array<f32, 4>>(rest)), s.put(s.y_buf, std::span<const std::array<f32, 4>>(rest)),
                     s.put(s.v_buf, std::span<const std::array<f32, 4>>(zeros).first(n)),
                     s.put(s.hist_buf, std::span<const std::array<f32, 4>>(zeros)),
                     s.put(s.raw_buf, std::span<const std::array<f32, 4>>(zeros).first(n)),
                     s.put(s.dir_buf, std::span<const std::array<f32, 4>>(zeros).first(n)),
                     s.put(s.rstat_buf, std::span<const std::array<f32, 4>>(rstat))}) {
        if (!res) return res;
    }
    s.finalized = true;
    return {};
}

Result<void> NedoSolver::set_frame(u32 region, const NedoRegionFrame& f, bool reset) {
    Impl& s = *impl_;
    if (!s.finalized || region >= s.regions.size()) return make_error(ErrorCode::InvalidArgument, "NedoSolver: unknown region.");
    const NedoRegionDesc& d = s.regions[region];
    if (f.targets.size() != d.rest.size() || f.target_velocity.size() != d.rest.size() ||
        f.dm_inv_columns.size() != d.tets.size() || f.volume.size() != d.tets.size()) {
        return make_error(ErrorCode::InvalidArgument, "NeDO frame sizes disagree with the region.");
    }
    std::vector<std::array<f32, 4>> tgt(d.rest.size()), vel(d.rest.size());
    for (usize i = 0; i < d.rest.size(); ++i) {
        tgt[i] = {f.targets[i].x, f.targets[i].y, f.targets[i].z, 0.0f};
        vel[i] = {f.target_velocity[i].x, f.target_velocity[i].y, f.target_velocity[i].z, 0.0f};
    }
    std::vector<TetRestGpu> tr(d.tets.size());
    for (usize t = 0; t < d.tets.size(); ++t) {
        const auto& c = f.dm_inv_columns[t];
        tr[t] = {{c[0].x, c[0].y, c[0].z, 0.0f}, {c[1].x, c[1].y, c[1].z, 0.0f}, {c[2].x, c[2].y, c[2].z, 0.0f},
                 {f.volume[t].x, f.volume[t].y, 0.0f, 0.0f}};
    }
    const std::array<std::array<f32, 4>, 2> caps{{{f.core_a.x, f.core_a.y, f.core_a.z, f.core_radius}, {f.core_b.x, f.core_b.y, f.core_b.z, 0.0f}}};
    const u64 nb = u64{s.node_base[region]} * 16u;
    for (auto res : {s.put(s.target_buf, std::span<const std::array<f32, 4>>(tgt), nb),
                     s.put(s.tvel_buf, std::span<const std::array<f32, 4>>(vel), nb),
                     s.put(s.trest_buf, std::span<const TetRestGpu>(tr), u64{s.tet_base[region]} * sizeof(TetRestGpu)),
                     s.put(s.caps_buf, std::span<const std::array<f32, 4>>(caps), u64{region} * 32u)}) {
        if (!res) return res;
    }
    if (reset) {
        const std::vector<std::array<f32, 4>> zero(d.rest.size(), {0.0f, 0.0f, 0.0f, 0.0f});
        if (auto r = s.put(s.x_buf, std::span<const std::array<f32, 4>>(tgt), nb); !r) return r;
        if (auto r = s.put(s.v_buf, std::span<const std::array<f32, 4>>(vel), nb); !r) return r;
        if (auto r = s.put(s.hist_buf, std::span<const std::array<f32, 4>>(zero), nb * 2u); !r) return r;
        if (auto r = s.put(s.hist_buf, std::span<const std::array<f32, 4>>(zero), nb * 2u + d.rest.size() * 16u); !r) return r;
    }
    return {};
}

Result<void> NedoSolver::record(rhi::IRhiCommandList& cmd, const NedoParams& p) {
    Impl& s = *impl_;
    if (!s.finalized) return make_error(ErrorCode::InvalidArgument, "NedoSolver is not finalized.");
    const auto off = nedo_weight_offsets();
    ConstantsGpu c{};
    c.counts = {s.nodes, s.tets, static_cast<u32>(s.regions.size()), 0u};
    c.phys = {p.dt, std::exp(-p.damping * p.dt), p.goal_w2, p.core_k};
    c.lame = {p.mu, p.lambda, p.max_log_scale, 0.0f};
    for (usize i = 0; i < 6; ++i) c.woff[i] = {off[i * 4], off[i * 4 + 1], off[i * 4 + 2], off[i * 4 + 3]};
    for (u32 m = 0; m < 3; ++m) {
        c.counts[3] = m;
        if (auto r = s.put(s.ubo[m], std::span<const ConstantsGpu>(&c, 1)); !r) return r;
    }
    const std::array<rhi::BufferHandle, kBindings - 1> bufs{s.weights, s.node_buf, s.inc_buf, s.nbr_buf, s.tet_buf, s.region_buf,
                                                            s.target_buf, s.tvel_buf, s.trest_buf, s.caps_buf, s.x_buf, s.v_buf,
                                                            s.y_buf, s.inert_buf, s.raw_buf, s.hist_buf, s.rstat_buf, s.act_buf, s.dir_buf};
    const auto bind = [&](u32 pso, u32 mode) {
        cmd.set_compute_pipeline(s.psos[pso]);
        cmd.set_uniform_buffer(0, 0, s.ubo[mode], 0, sizeof(ConstantsGpu));
        for (u32 b = 1; b < kBindings; ++b) cmd.set_storage_buffer(0, b, bufs[b - 1u]);
    };
    const u32 groups = (s.nodes + kNodesPerGroup - 1u) / kNodesPerGroup;
    const u32 regions = static_cast<u32>(s.regions.size());
    bind(0, 0);
    cmd.dispatch((s.nodes + 63u) / 64u, 1, 1, "nedo_begin");
    for (u32 it = 0; it < p.iterations; ++it) {
        bind(1, it == 0 ? 0u : 1u);
        cmd.dispatch(regions, 1, 1, "nedo_grad");
        bind(2, 0);
        cmd.dispatch(groups, 1, 1, "nedo_encode");
        bind(3, 0);
        cmd.dispatch(groups, 1, 1, "nedo_block");
    }
    bind(1, 2);
    cmd.dispatch(regions, 1, 1, "nedo_grad");
    return {};
}

Result<std::vector<Vec3>> NedoSolver::read_positions(u32 region) {
    Impl& s = *impl_;
    if (!s.finalized || region >= s.regions.size()) return make_error(ErrorCode::InvalidArgument, "NedoSolver: unknown region.");
    const u64 n = s.regions[region].rest.size();
    auto staging = s.device->create_buffer({.size_bytes = n * 16u, .cpu_readable = true, .debug_name = "nedo_read"});
    if (!staging) return std::unexpected(staging.error());
    auto cmd = s.device->create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    (*cmd)->copy_buffer(s.x_buf, *staging, n * 16u, u64{s.node_base[region]} * 16u, 0);
    (*cmd)->end();
    if (auto r = s.device->submit(**cmd); !r) return std::unexpected(r.error());
    std::vector<std::array<f32, 4>> raw(n);
    auto ok = s.device->read_buffer(*staging, std::span<u8>(reinterpret_cast<u8*>(raw.data()), n * 16u));
    s.device->destroy_buffer(*staging);
    if (!ok) return std::unexpected(ok.error());
    std::vector<Vec3> out(n);
    for (usize i = 0; i < n; ++i) out[i] = Vec3(raw[i][0], raw[i][1], raw[i][2]);
    return out;
}

void NedoSolver::destroy() {
    if (!impl_ || !impl_->device) return;
    Impl& s = *impl_;
    s.device->wait_idle();
    for (rhi::BufferHandle* b : s.all()) {
        if (b->is_valid()) s.device->destroy_buffer(*b);
    }
    for (auto& p : s.psos) {
        if (p.is_valid()) s.device->destroy_compute_pipeline(p);
    }
    for (auto& sh : s.shaders) {
        if (sh.is_valid()) s.device->destroy_shader(sh);
    }
    *impl_ = Impl{};
}

} // namespace yr::render
