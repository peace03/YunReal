// Phase J-4: the face preset of a SkinnedCharacter (`face`: a .face.json). The character's mesh is copied once per
// (character, preset), refined and moved by facial::sculpt_face; everything built from the mesh afterwards (LODs,
// ARKit shapes, skin and eye data, hair) sees the new face. Characters without the field never reach this file.

#include "runtime_character_state.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

constexpr usize kMaxRecipeBytes = 64 * 1024;

/// The four strongest influences of the mean of two vertices.
void blend_influences(const animation::SkinnedMeshData& m, u32 a, u32 b, std::array<u32, 4>& joints, Vec4& weights) {
    std::array<std::pair<u32, f32>, 8> all{};
    usize n = 0;
    for (const u32 v : {a, b}) {
        for (glm::length_t q = 0; q < 4; ++q) {
            const u32 j = m.joints[v][static_cast<usize>(q)];
            const f32 w = 0.5f * m.weights[v][q];
            if (w <= 0.0f) continue;
            const auto end = all.begin() + static_cast<std::ptrdiff_t>(n);
            const auto it = std::find_if(all.begin(), end, [&](const auto& k) { return k.first == j; });
            if (it != end) {
                it->second += w;
            } else {
                all[n++] = {j, w};
            }
        }
    }
    std::sort(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(n), [](const auto& x, const auto& y) { return x.second != y.second ? x.second > y.second : x.first < y.first; });
    joints = {0, 0, 0, 0};
    weights = Vec4(0.0f);
    f32 sum = 0.0f;
    for (usize q = 0; q < (std::min)(n, usize{4}); ++q) {
        joints[q] = all[q].first;
        weights[static_cast<glm::length_t>(q)] = all[q].second;
        sum += all[q].second;
    }
    weights /= (std::max)(sum, 1e-12f);
}

} // namespace

std::vector<f32> character_detail::head_weights(const animation::GltfRig& rig, u32 head) {
    const animation::SkinnedMeshData& mesh = rig.meshes.front();
    std::vector<f32> out(mesh.positions.size(), 0.0f);
    for (usize v = 0; v < out.size(); ++v) {
        for (u32 q = 0; q < 4; ++q) {
            if (mesh.joints[v][q] == head) out[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
        }
    }
    return out;
}

Result<void> EngineRuntime::Impl::CharacterRuntime::sculpt(Asset& out, const std::filesystem::path& face_file, const std::string& key) {
    std::ifstream in(face_file, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Face preset not found.", character_detail::key_of(face_file));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.size() > kMaxRecipeBytes) return make_error(ErrorCode::InvalidArgument, "Face preset is larger than 64 KB.", character_detail::key_of(face_file));
    auto recipe = facial::parse_face_recipe(text);
    if (!recipe) return std::unexpected(recipe.error());

    const animation::CharacterAsset& source = *out.asset;
    const i32 head = animation::find_joint(source.rig.skin.joints, "head");
    if (head < 0 || static_cast<usize>(head) >= source.rig.skin.inverse_bind_matrices.size()) {
        return make_error(ErrorCode::NotFound, "Face preset: the character has no 'head' joint.", source.path);
    }
    const animation::SkinnedMeshData& mesh = source.rig.meshes.front();
    facial::FaceBuildParams params;
    params.head_joint = Vec3(glm::inverse(source.rig.skin.inverse_bind_matrices[static_cast<usize>(head)])[3]);
    auto face = facial::sculpt_face(mesh.positions, mesh.normals, mesh.indices, character_detail::head_weights(source.rig, static_cast<u32>(head)), params, *recipe);
    if (!face) return std::unexpected(face.error());

    auto copy = std::make_shared<animation::CharacterAsset>(source);
    copy->path = key;
    copy->walk = copy->stop = nullptr; // point into the copy's own description
    for (const animation::ClipLocomotion& l : copy->crig.desc().locomotion) {
        if (l.clip == "walk") copy->walk = &l;
        if (l.clip == "stop") copy->stop = &l;
    }
    out.rest_normals = mesh.normals;
    out.rest_indices = mesh.indices;
    animation::SkinnedMeshData& m = copy->rig.meshes.front();
    m.positions = std::move(face->positions);
    m.normals = std::move(face->normals);
    m.indices = std::move(face->indices);
    m.joints.reserve(m.positions.size());
    m.weights.reserve(m.positions.size());
    for (const auto& [a, b] : face->parents) {
        std::array<u32, 4> joints{};
        Vec4 weights(0.0f);
        blend_influences(m, a, b, joints, weights);
        m.joints.push_back(joints);
        m.weights.push_back(weights);
        if (!m.uvs.empty()) m.uvs.push_back(0.5f * (m.uvs[a] + m.uvs[b]));
    }
    out.face_parents = std::move(face->parents);
    out.face_before = face->before;
    out.face_after = face->after;
    out.sculpt_ms = face->build_ms;
    out.lid_ball_m = face->lid_ball_m;
    out.asset = std::move(copy);
    return {};
}

#endif

} // namespace yr::runtime
