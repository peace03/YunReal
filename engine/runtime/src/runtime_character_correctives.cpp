// Phase J-2b: runtime glue of the pose correctives. A SkinnedCharacter with pose_correctives > 0 reads the
// .correctives.bin its .character.json names (once, counted in load_ms), evaluates it on the frames the
// instance is skinned and hands the corrected bind surface to the skinning dispatch. Characters without the
// field never reach this file.

#include "runtime_character_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) { return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count(); }

} // namespace

Result<void> EngineRuntime::Impl::CharacterRuntime::update_correctives(Instance& inst, f32 weight, Asset& a, std::span<const Mat4> palette) {
    const animation::SkinnedMeshData& mesh = a.asset->rig.meshes.front();
    if (!a.correctives_read) {
        a.correctives_read = true;
        const auto l0 = Clock::now();
        const auto& name = a.asset->crig.desc().correctives;
        if (!name) {
            a.correctives_error = "The character has no pose correctives (character.condition of a source that carries them).";
        } else {
            const auto file = character_detail::from_utf8(a.asset->path).parent_path() / character_detail::from_utf8(*name);
            auto c = animation::read_pose_correctives(character_detail::key_of(file));
            if (c) {
                if (auto ok = animation::validate_pose_correctives(*c, a.asset->crig.joint_count()); !ok) c = std::unexpected(ok.error());
            }
            if (c && !a.face_parents.empty() && c->vertex_count == a.rest_normals.size()) animation::append_vertex_blends(*c, a.face_parents);
            if (!c) {
                a.correctives_error = describe(c.error());
            } else if (c->vertex_count != mesh.positions.size()) {
                a.correctives_error = "Pose correctives do not match the character mesh.";
            } else {
                a.correctives = std::make_shared<const animation::PoseCorrectives>(std::move(*c));
                a.surface = std::make_shared<const animation::CorrectedSurface>(mesh);
            }
        }
        load_ms += ms_since(l0);
    }
    if (!a.correctives) return make_error(ErrorCode::NotFound, a.correctives_error);
    if (!inst.correctives) inst.correctives = std::make_unique<Correctives>();
    Correctives& c = *inst.correctives;
    const auto t0 = Clock::now();
    if (c.weight != weight || !std::ranges::equal(c.palette, palette)) { // a held pose keeps its surface
        c.offsets.resize(a.correctives->vertex_count);
        c.stats = animation::evaluate_pose_correctives(*a.correctives, palette, c.offsets, c.scratch);
        a.surface->update(mesh, c.offsets, weight, c.positions, c.normals);
        c.palette.assign(palette.begin(), palette.end());
        c.weight = weight;
    }
    auto queued = skinning.set_rest_surface(inst.skin, c.positions, c.normals);
    c.update_ms = ms_since(t0);
    correctives_ms += c.update_ms;
    return queued;
}

#endif

} // namespace yr::runtime
