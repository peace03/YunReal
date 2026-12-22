// Item 204 (Phase D1-b): runtime glue of the soft tissue. A SkinnedCharacter with a non-empty
// `soft_tissue` list gets the preset regions of its asset (built once, counted in load_ms), one
// XPBD solver per region and a GPU embedding on its skin instance. The solvers step on the frames
// the instance is skinned, only while the URO interval is 1 (far characters stay pure LBS), and
// their node offsets go to CharacterSkinning::set_soft_offsets. Characters without the field never
// reach this file.

#include "runtime_character_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

} // namespace

Result<void> EngineRuntime::Impl::CharacterRuntime::update_soft(Instance& inst, const ecs::SkinnedCharacter& c, Asset& a,
                                                                f32 dt, const Mat4& model, u32 lod_interval) {
    const std::vector<std::string> wanted = animation::parse_soft_tissue_list(c.soft_tissue);
    std::string key;
    for (const auto& n : wanted) key += n + ",";
    // Item 225: with a facial player the face region swings about the morphed rest shape and only its
    // elastic part (cheeks, jaw line) follows; eyelids and lips stay on the morphed skin.
    const bool face = inst.facial && inst.facial->embedded && a.face != nullptr;
    if (face && !wanted.empty()) key += "|facial";
    if (key != inst.soft_key) {
        inst.soft_key = key;
        inst.soft_regions.clear();
        inst.soft.clear();
        inst.soft_stats.clear();
        inst.soft_step_ms.clear();
        inst.soft_explosions.clear();
        inst.soft_active = false;
        if (!wanted.empty() && !a.soft_built) {
            a.soft_built = true;
            const auto l0 = Clock::now();
            auto descs = animation::default_soft_tissue_regions(a.asset->crig);
            auto built = descs ? animation::build_soft_tissue_regions(a.asset->crig, a.asset->rig.meshes.front(), *descs)
                               : Result<std::vector<animation::SoftTissueMesh>>(std::unexpected(descs.error()));
            if (built) {
                a.soft = std::move(*built);
            } else {
                a.soft_error = describe(built.error());
                spdlog::warn("Soft tissue disabled for {}: {}", a.asset->path, a.soft_error);
            }
            load_ms += ms_since(l0);
        }
        std::vector<render::CharacterSoftEmbed> embed;
        std::vector<u8> taken(a.asset->rig.meshes.front().positions.size(), 0);
        u32 base = 0;
        for (const auto& name : wanted) {
            const auto it = std::ranges::find_if(a.soft, [&](const animation::SoftTissueMesh& m) { return m.name == name; });
            if (it == a.soft.end()) continue; // unknown name: ignored (status lists the active regions)
            const animation::SoftTissueMesh& m = *it;
            const bool masked = face && m.name == "face";
            if (masked && a.face_basis.nodes != m.rest.size()) {
                const auto l0 = Clock::now();
                a.face_basis = facial::build_node_basis(*a.face, static_cast<u32>(m.rest.size()), m.embed_vertex,
                                                        m.embed_nodes, m.embed_weights);
                load_ms += ms_since(l0);
            }
            for (usize k = 0; k < m.embed_vertex.size(); ++k) {
                const u32 v = m.embed_vertex[k];
                if (v >= taken.size() || taken[v]) continue; // overlapping regions: the first one wins
                if (masked && a.face_regions.elastic[v] <= 0.0f) continue;
                taken[v] = 1;
                render::CharacterSoftEmbed e{.vertex = v, .weights = m.embed_weights[k]};
                for (u32 q = 0; q < animation::kSoftEmbedNodes; ++q) e.nodes[q] = m.embed_nodes[k][q] + base;
                if (masked) {
                    for (f32& w : e.weights) w *= a.face_regions.elastic[v];
                }
                embed.push_back(e);
            }
            base += static_cast<u32>(m.rest.size());
            inst.soft_regions.push_back(static_cast<u32>(it - a.soft.begin()));
        }
        if (auto r = skinning.set_soft_embedding(inst.skin, embed, base); !r) return r;
        inst.soft.resize(inst.soft_regions.size());
        inst.soft_stats.assign(inst.soft_regions.size(), {});
        inst.soft_step_ms.assign(inst.soft_regions.size(), 0.0);
        inst.soft_explosions.assign(inst.soft_regions.size(), 0u);
        inst.soft_offsets.assign(base, Vec4(0.0f));
    }
    if (inst.soft_regions.empty()) return {};
    if (lod_interval != 1u) { // URO: far characters keep the plain skin (the embedding is not queued)
        inst.soft_active = false;
        return {};
    }
    const std::span<const Mat4> palette = inst.anim->palette();
    animation::SoftTissueParams params{};
    params.substeps = std::clamp(c.soft_substeps, 1u, 16u);
    if (soft_bench) {
        dt = 1.0f / 60.0f;
        params.sleep_speed = 0.0f;
    }
    const auto t_step = Clock::now(); // region builds above are load_ms, not soft_ms
    usize base = 0;
    for (usize r = 0; r < inst.soft_regions.size(); ++r) {
        const animation::SoftTissueMesh& m = a.soft[inst.soft_regions[r]];
        animation::SoftTissueSolver& s = inst.soft[r];
        const auto s0 = Clock::now();
        std::span<const Vec3> rest_delta;
        if (face && m.name == "face") {
            inst.soft_rest_delta.resize(m.rest.size());
            facial::accumulate_node_basis(a.face_basis, inst.facial->player.weights(), inst.soft_rest_delta);
            rest_delta = inst.soft_rest_delta;
        }
        if (!inst.soft_active || s.params().substeps != params.substeps || s.params().sleep_speed != params.sleep_speed) {
            s.reset(m, params, palette, model, rest_delta);
        }
        const f32 activation = m.flex[0] >= 0 ? -1.0f : std::clamp(c.soft_activation, 0.0f, 1.0f);
        inst.soft_stats[r] = s.step(dt, palette, model, activation, rest_delta);
        inst.soft_explosions[r] += inst.soft_stats[r].exploded ? 1u : 0u;
        std::ranges::copy(s.node_offsets(), inst.soft_offsets.begin() + static_cast<std::ptrdiff_t>(base));
        base += m.rest.size();
        inst.soft_step_ms[r] = ms_since(s0);
    }
    inst.soft_active = true;
    if (auto r = skinning.set_soft_offsets(inst.skin, inst.soft_offsets); !r) return r;
    soft_ms += ms_since(t_step);
    return {};
}

#endif

} // namespace yr::runtime
