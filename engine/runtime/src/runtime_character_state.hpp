// Item 202 (Phase D1-a): character runtime state shared by runtime_character*.cpp (PHASE3 only).
#pragma once

#include "runtime_internal.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/anim/anim_graph.hpp"
#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/character_limits.hpp"
#include "yunreal/animation/garment.hpp"
#include "yunreal/animation/hair_groom.hpp"
#include "yunreal/animation/skin_look.hpp"
#include "yunreal/animation/pose_correctives.hpp"
#include "yunreal/animation/soft_tissue.hpp"
#include "yunreal/animation/vat_bake.hpp"
#include "yunreal/facial/blendshapes.hpp"
#include "yunreal/facial/expression.hpp"
#include "yunreal/facial/face_sculpt.hpp"
#include "yunreal/facial/face_shapes.hpp"
#include "yunreal/facial/facial_player.hpp"
#include "yunreal/render/character_skinning.hpp"
#include "yunreal/render/hair_strands.hpp"
#include "yunreal/render/skin_shading.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace yr::runtime {

namespace character_detail {

[[nodiscard]] inline std::array<f32, 16> to_arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), &m, sizeof(a));
    return a;
}

[[nodiscard]] inline std::string key_of(const std::filesystem::path& p) {
    const auto u = p.lexically_normal().generic_u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] inline std::filesystem::path from_utf8(const std::string& s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] inline f32 wrap_pi(f32 a) {
    constexpr f32 kPi = 3.14159265f;
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

/// Influence of the head joint per vertex.
[[nodiscard]] std::vector<f32> head_weights(const animation::GltfRig& rig, u32 head);

[[nodiscard]] inline u64 mix(u64 x) {
    x ^= x >> 33u;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33u;
    return x;
}

[[nodiscard]] inline animation::AnimLod forced_lod(const std::string& lod, f32 screen_px) {
    if (lod == "full") return animation::select_anim_lod(1e6f);
    if (lod == "half") return animation::select_anim_lod(200.0f);
    if (lod == "quarter") return animation::select_anim_lod(1.0f);
    return animation::select_anim_lod(screen_px);
}

} // namespace character_detail

struct EngineRuntime::Impl::CharacterRuntime {
    render::CharacterSkinning skinning;
    const CharacterPrefetch* prefetched = nullptr; ///< item 236: parsed by a level transition's worker
    /// Mesh LOD (meshoptimizer, same vertices): {first_index, index_count} per level, picked from the
    /// URO interval (1 / 2 / 4 = LOD0 / LOD1 / LOD2). `indices` = LOD0 followed by LOD1 and LOD2.
    using LodTable = std::array<std::array<u32, 2>, 3>;
    struct Asset {
        std::shared_ptr<const animation::CharacterAsset> asset;
        u32 mesh_id = 0;
        LodTable lod{};
        std::vector<u32> indices;
        // Phase J-4: the mesh is a refined copy shaped by a .face.json (empty = the character's own mesh).
        std::vector<Vec3> rest_normals;                ///< of the source vertices
        std::vector<u32> rest_indices;
        std::vector<std::array<u32, 2>> face_parents;  ///< per added vertex
        facial::FaceMeasures face_before, face_after;
        f32 lid_ball_m = 0.0f;                         ///< 0 = the eyes keep their source shape
        f64 sculpt_ms = 0.0;
        // Item 204: soft tissue preset regions, built on the first request (load_ms).
        std::vector<animation::SoftTissueMesh> soft;
        bool soft_built = false;
        std::string soft_error;
        std::shared_ptr<const animation::OzzCharacterAnimations> ozz; ///< Item 212: YR_ANIM_OZZ
        std::shared_ptr<const anim::AnimLibrary> anim_lib; ///< Phase G3-a: lazy AnimLibrary (null when unused)
        // Item 221: procedural ARKit-52 face shapes, built on the first facial request (load_ms).
        std::shared_ptr<const facial::BlendshapeSet> face;
        facial::FaceBuildReport face_report;
        facial::FaceRegions face_regions; ///< Item 225: eyelid coordinates, soft tissue pin mask
        facial::NodeBasis face_basis;     ///< Item 225: morph displacement of the "face" soft region nodes
        bool face_built = false;
        std::string face_error;
        // Phase J-2b: pose correctives, read on the first request (load_ms).
        std::shared_ptr<const animation::PoseCorrectives> correctives;
        std::shared_ptr<const animation::CorrectedSurface> surface;
        bool correctives_read = false;
        std::string correctives_error;
    };
    struct Correctives { ///< Phase J-2b, one instance
        std::vector<Mat4> palette; ///< pose of the arrays below
        f32 weight = -1.0f;
        std::vector<Vec3> offsets, positions, normals;
        animation::CorrectiveScratch scratch;
        animation::CorrectiveStats stats;
        f64 update_ms = 0.0;
    };
    /// Item 221 (runtime_facial.cpp): facial player of one instance, created by facial.play / facial.set
    /// (characters never touched by them have none). The morph is the facial stage of
    /// CharacterSkinning (item 225): morph -> skinning -> soft tissue delta.
    struct Facial {
        facial::FacialPlayer player;
        std::vector<Vec3> deltas;   ///< bind-space morph of the face union vertices
        std::vector<Vec4> offsets;  ///< model-space offsets after the LBS blend
        std::vector<Vec3> normals;  ///< Item 225: bind-space morphed normals of the same vertices
        std::vector<render::CharacterFaceFrame> frame;
        bool shading = true;        ///< Item 225: morphed normals + eyelid shading (false = item 221 look)
        bool embedded = false;
        f32 max_normal_turn_deg = 0.0f;
        u32 applied_targets = 0;
        f32 max_offset_m = 0.0f;
        f64 update_ms = 0.0;
        f64 update_ms_max = 0.0;
        u64 updates = 0;
    };
    /// Phase I-1b (runtime_character_garment.cpp): garments of one list built for one asset, shared by the
    /// characters that wear them.
    struct GarmentSet {
        animation::SewnGarment sewn;
        std::vector<u32> mesh;             ///< per layer: CharacterSkinning mesh
        std::vector<std::string> material; ///< per layer: .yun.mat.json, "" = plain grey
    };
    std::unordered_map<std::string, Result<std::shared_ptr<const GarmentSet>>> garment_sets;
    struct Garments {
        std::string list; ///< component value they were built from
        std::shared_ptr<const GarmentSet> set;
        struct Layer {
            u32 skin = 0;
            animation::SewnDisplayFrame frame;
        };
        std::vector<Layer> layers;
        std::unique_ptr<animation::GarmentSolver> solver;
        std::vector<Mat4> palette; ///< pose of the last step
        Mat4 root{1.0f};
        animation::GarmentStepStats last{};
        f64 update_ms = 0.0;
        u64 updated_frame = 0;
        u32 resets = 0;
    };
    /// Phase J-1 (runtime_character_hair.cpp): a groom built for one asset and recipe, shared while worn.
    struct HairSet {
        animation::HairGroom groom;
        u32 joint = 0; ///< palette index of the head
    };
    std::unordered_map<std::string, std::weak_ptr<const HairSet>> hair_sets;
    struct Hair {
        std::string source; ///< component value it was built from
        std::shared_ptr<const HairSet> set; ///< null: the build failed (reported once)
        u32 gpu = 0;
        rhi::BufferHandle shadow_vb, shadow_ib;
        u32 shadow_indices = 0;
        Mat4 pose{1.0f};    ///< skinning matrix of the head joint
        Mat4 prev_head{1.0f};
        bool has_prev = false;
    };
    render::HairStrands hair;
    std::vector<render::HairDraw> hair_draws; ///< this frame
    /// Phase J-3 (runtime_character_skin.cpp): bind data of one asset and recipe, shared while drawn.
    struct SkinSet {
        SkinSet() = default;
        SkinSet(const SkinSet&) = delete;
        SkinSet& operator=(const SkinSet&) = delete;
        ~SkinSet();
        render::SkinShading* owner = nullptr;
        rhi::IRhiDevice* device = nullptr;
        std::string name;
        std::array<std::filesystem::path, 3> maps; ///< colour, gray, normal ("" = without)
        render::SkinMaterial material;
        std::shared_ptr<const render::SkinMaterial> shared; ///< `material` with the current texture handles
        u32 joint = 0; ///< palette index of the head
        u32 body = 0, eyes = 0;
        rhi::BufferHandle eye_vb, eye_ib;
        u32 eye_indices = 0;
        u32 jaw_indices = 0;       ///< Phase J-4b: lower teeth, after the eyes and the upper ones
        Vec3 jaw_pivot{0.0f};
        f32 jaw_scale = 1.0f;
        // Phase J-3b.
        animation::WrinkleRecipe wrinkles;
        std::array<animation::EyeOpening, 2> openings; ///< half_width 0 = none
        u32 lashes = 0;
        facial::FaceStrain strain;                     ///< of the asset's morph, empty without wrinkles
    };
    std::unordered_map<std::string, std::weak_ptr<SkinSet>> skin_sets;
    struct SkinLook {
        std::string source; ///< component value it was built from
        std::shared_ptr<SkinSet> set; ///< null: the build failed (reported once)
        Mat4 pose{1.0f};
        Mat4 prev_head{1.0f}, prev_jaw{1.0f};
        bool has_prev = false;
        // Phase J-3b: the expression of this frame (null = rest) and its strain per vertex.
        std::shared_ptr<const render::SkinFaceFrame> face;
        rhi::BufferHandle tension;
        std::vector<Vec2> strain;
        std::vector<u32> packed;
    };
    render::SkinShading skin_shading;
    std::vector<render::SkinDraw> skin_draws; ///< this frame
    using TextureLookup = std::function<rhi::TextureHandle(const std::filesystem::path&, bool srgb)>;
    static u32 lod_level(u32 interval) { return interval >= 4u ? 2u : interval >= 2u ? 1u : 0u; }
    std::unordered_map<std::string, Asset> assets;
    struct Instance {
        std::string key;
        std::unique_ptr<animation::CharacterAnimator> anim;
        u32 skin = 0;
        std::array<f32, 16> prev_model{};
        bool has_prev = false;
        f32 pending_dt = 0.0f;
        f32 facing = 0.0f;
        bool facing_init = false;
        f32 pause_left = 0.0f;
        f32 reach_timer = 0.0f;
        bool reached = false;
        animation::AnimatorInput last_motion{}; ///< held while the simulation is paused (dt == 0)
        u32 lod_interval = 1;
        bool skinned = false;
        u64 seen = 0;
        // Item 204 soft tissue (runtime_character_soft.cpp)
        std::string soft_key;                          ///< region list the embedding was built for
        std::vector<u32> soft_regions;                 ///< indices into Asset::soft
        std::vector<animation::SoftTissueSolver> soft;
        std::vector<animation::SoftTissueStepStats> soft_stats;
        std::vector<f64> soft_step_ms;
        std::vector<u32> soft_explosions;
        std::vector<Vec4> soft_offsets;
        std::vector<Vec3> soft_rest_delta;             ///< Item 225: morph of the face region nodes
        bool soft_active = false;                      ///< solvers reset and stepping (near: URO interval 1)
        std::unique_ptr<Garments> garments;            ///< Phase I-1b, null unless the component lists garments
        std::unique_ptr<Hair> hair;                    ///< Phase J-1, null unless the component names a recipe
        std::unique_ptr<SkinLook> skin_look;           ///< Phase J-3, null unless the component names a recipe
        std::unique_ptr<Correctives> correctives;      ///< Phase J-2b, null unless pose_correctives > 0
        std::unique_ptr<Facial> facial;                ///< Item 221, null unless a facial tool used it
        std::unique_ptr<anim::AnimGraphInstance> anim_graph; ///< Phase G3-a, null unless anim_graph.attach used it
        Vec3 root_motion_accum{0.0f};
        f32 root_motion_yaw_rad = 0.0f;
    };
    std::unordered_map<u64, Instance> instances;
    f64 soft_ms = 0.0;      ///< Item 204: CPU ms of every soft tissue step, last frame
    bool soft_bench = false; ///< fixed 1/60 s steps, no sleeping (MCP cost bench)
    f64 garment_ms = 0.0;    ///< Phase I-1b: CPU ms of every garment step + display mesh, last frame
    f64 correctives_ms = 0.0; ///< Phase J-2b: CPU ms of every pose corrective update, last frame
    f64 facial_ms = 0.0;     ///< Item 221: CPU ms of every facial update (player + morph + LBS), last frame
    struct Crowd {
        std::string key;
        rhi::BufferHandle frames, vb, ib;
        u32 index_count = 0;
        animation::VatClip clip;
        std::vector<Mat4> local;
        std::vector<f32> phase;
        f32 time = 0.0f;
        f32 prev_frame_time = 0.0f;
        std::array<f32, 6> bounds{};
        u64 seen = 0;
        bool failed = false; ///< bake / upload failed: skipped (no retry) until the entity goes away
    };
    std::unordered_map<u64, Crowd> crowds;
    rhi::IRhiDevice* device = nullptr;
    f32 last_sim_time = -1.0f;
    u64 frame = 0;
    bool pass_needed = false;
    bool failed = false;
    std::string error;
    f64 animate_ms = 0.0;
    f64 animate_ms_max = 0.0;
    f64 vat_bake_ms = 0.0;
    f64 load_ms = 0.0; ///< one-time asset loads + bakes, excluded from animate_ms
    std::string rt_mode = "refit";
    std::vector<Mat4> scrub_palette; ///< item 205: forensic timeline pose of the character being drawn
    /// Item 207: a character / crowd with invalid input or a failed load is skipped (the frame and the
    /// other characters go on); warned once per entity, counted per frame for character.status.
    u32 skipped = 0;
    std::string skip_error;
    std::unordered_set<u64> warned;
    std::unordered_map<std::string, Error> failed_assets; ///< load failures, not retried every frame
    void skip(u64 entity, const Error& e);

    void retire_crowd(Crowd& c) {
        for (auto* b : {&c.frames, &c.vb, &c.ib}) {
            if (b->is_valid()) device->destroy_buffer(*b);
            *b = {};
        }
    }
    ~CharacterRuntime() {
        if (!device) return;
        device->wait_idle();
        for (auto& [id, c] : crowds) retire_crowd(c);
        for (auto& [id, inst] : instances) {
            drop_hair(inst);
            drop_skin(inst);
        }
        hair.destroy(*device);
        skin_shading.destroy(*device);
        skinning.destroy();
    }

    /// Cached; a failed load is remembered (failed_assets) and returned again without reloading.
    /// `face`: a .face.json preset ("" = none); each (character, preset) pair is an asset of its own.
    Result<Asset*> asset(const std::filesystem::path& scene_dir, const std::string& rel, const std::string& face = {});
    /// Phase J-4 (runtime_character_face.cpp): replaces out.asset by a copy with the sculpted head.
    Result<void> sculpt(Asset& out, const std::filesystem::path& face_file, const std::string& key);
    /// Item 204: soft tissue of one skinned instance this frame (embedding, solver steps, offsets).
    Result<void> update_soft(Instance& inst, const ecs::SkinnedCharacter& c, Asset& a, f32 dt, const Mat4& model,
                             u32 lod_interval);
    /// Phase I-1b: builds the listed garments once, steps them on this frame's pose, queues the vertices.
    Result<void> update_garments(Instance& inst, const std::string& list, const Asset& a, const std::filesystem::path& scene_dir,
                                 f32 dt, const Mat4& model, std::span<const Mat4> palette);
    Result<std::shared_ptr<const GarmentSet>> garment_set(const std::filesystem::path& scene_dir, const std::string& list, const Asset& a);
    void drop_garments(Instance& inst);
    /// Phase I-1b: G-Buffer / CSM draws and BLAS geometry of the worn garments.
    void emit_garments(const Instance& inst, const std::filesystem::path& scene_dir, const std::array<f32, 16>& model,
                       const std::array<f32, 16>& prev_model, bool ray_traced, std::vector<render::PbrDrawItem>& draws,
                       std::vector<render::RtDrawItem>* rt) const;
    /// Phase J-1: grows / uploads the groom once, then follows the head joint of this pose.
    Result<void> update_hair(Instance& inst, const std::string& want, const Asset& a, const std::filesystem::path& scene_dir,
                             std::span<const Mat4> palette);
    Result<std::shared_ptr<const HairSet>> hair_set(const std::filesystem::path& scene_dir, const std::string& hair, const Asset& a);
    void drop_hair(Instance& inst);
    void emit_hair(Instance& inst, const Mat4& model, std::vector<render::PbrDrawItem>& draws);
    /// Phase J-3: builds the skin's bind data once, then follows the head joint (eyeballs).
    Result<void> update_skin(Instance& inst, const std::string& want, Asset& a, const std::filesystem::path& scene_dir,
                             std::span<const Mat4> palette);
    Result<std::shared_ptr<SkinSet>> skin_set(const std::filesystem::path& scene_dir, const std::string& skin, Asset& a);
    void drop_skin(Instance& inst);
    /// Phase J-3b: folds, lid margins and strain of this frame's expression (after update_facial).
    Result<void> update_skin_face(Instance& inst, const Asset& a);
    void emit_skin(Instance& inst, const render::PbrDrawItem& body, const Mat4& model, const TextureLookup& texture,
                   std::vector<render::PbrDrawItem>& draws);
    /// Phase J-2b: corrected bind surface of this pose, queued after the palette.
    Result<void> update_correctives(Instance& inst, f32 weight, Asset& a, std::span<const Mat4> palette);
    /// Item 221: builds the face shapes of the asset once (failure remembered in face_error).
    void build_face(Asset& a);
    /// Item 221: facial player step + morph offsets of one skinned instance this frame.
    Result<void> update_facial(Instance& inst, Asset& a, f32 dt);
    /// VatCrowd entities: bake on first sight, one instanced draw per mesh LOD, retire removed crowds.
    Result<void> update_crowds(flecs::world& w, const std::filesystem::path& scene_dir,
                               const EngineRuntime::Impl::CharacterFrameView& view, f32 dt,
                               const animation::GroundProbe& ground, std::vector<render::PbrDrawItem>& draws);
};

/// Item 221: label of a character entity (name, or "#id").
[[nodiscard]] inline std::string facial_label(const flecs::world& w, u64 id) {
    const flecs::entity e(w, id);
    if (!e.is_alive()) return {};
    const char* n = e.name().c_str();
    return (n != nullptr && n[0] != '\0') ? std::string(n) : "#" + std::to_string(id);
}

template <typename Fn>
Result<u32> EngineRuntime::Impl::facial_each(const std::string& entity, bool create, Fn&& fn) {
    if (!characters || characters->failed) {
        return make_error(ErrorCode::InvalidArgument, "No skinned character runtime (render a frame of a SkinnedCharacter scene first).");
    }
    auto& cr = *characters;
    const flecs::world& w = world.raw();
    u32 n = 0;
    for (auto& [id, inst] : cr.instances) {
        if (!entity.empty() && facial_label(w, id) != entity) continue;
        if (!inst.facial) {
            if (!create) continue;
            const auto it = cr.assets.find(inst.key);
            if (it == cr.assets.end()) continue;
            cr.build_face(it->second);
            inst.facial = std::make_unique<CharacterRuntime::Facial>();
        }
        fn(id, inst, *inst.facial);
        ++n;
    }
    if (n == 0) return make_error(ErrorCode::NotFound, "No animated SkinnedCharacter matches.", entity);
    return n;
}

} // namespace yr::runtime

#endif
