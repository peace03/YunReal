// ECR-G01 terrain colliders: one static Jolt HeightFieldShape per ecs::Terrain entity. Jolt wants a
// square power-of-two-friendly sample grid, so the terrain is padded and the padding is marked
// cNoCollisionValue (rays and characters fall through it). Its triangles split each cell along
// (x, z) -> (x + 1, z + 1), the same diagonal the clipmap renderer interpolates.
#include "physics_impl.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "yunreal/core/log.hpp"

#include <cstring>

namespace yr::physics {

namespace {

constexpr u32 kBlockSize = 4;
constexpr u32 kBitsPerSample = 8;
constexpr u32 kMaxSampleCount = 8192;

/// cut_collider holes among the ones the renderer draws (valid, first ecs::kMaxTerrainHoles of them):
/// a hole the renderer ignores must not open an invisible gap in the ground.
[[nodiscard]] std::vector<ecs::TerrainHole> collider_cuts(const ecs::Terrain& t) {
    std::vector<ecs::TerrainHole> out;
    u32 valid = 0;
    for (const ecs::TerrainHole& h : t.holes) {
        if (!ecs::terrain_hole_valid(h) || valid == ecs::kMaxTerrainHoles) continue; // the runtime warns
        ++valid;
        if (h.cut_collider) out.push_back(h);
    }
    return out;
}

/// Inputs the built shape depends on, as raw bytes (NaN compares equal to itself).
[[nodiscard]] std::string terrain_signature(const ecs::Terrain& t, const ecs::Transform& tr) {
    std::string sig = t.heightmap + '\n';
    const auto put = [&sig](const auto v) { sig.append(reinterpret_cast<const char*>(&v), sizeof v); };
    put(t.heightmap_width);
    put(t.heightmap_height);
    put(t.layer);
    for (f32 v : {t.sample_spacing_m, t.height_scale, t.height_offset, t.friction, tr.position[0], tr.position[1],
                  tr.position[2], tr.rotation_euler_deg[0], tr.rotation_euler_deg[1], tr.rotation_euler_deg[2],
                  tr.scale[0], tr.scale[1], tr.scale[2]}) {
        put(v);
    }
    for (const ecs::TerrainHole& h : collider_cuts(t)) {
        for (f32 v : {h.min[0], h.min[1], h.max[0], h.max[1]}) put(v);
    }
    return sig;
}

[[nodiscard]] bool identity_rotation_scale(const ecs::Transform& tr) {
    for (int i = 0; i < 3; ++i) {
        if (!(std::abs(tr.rotation_euler_deg[i]) < 1e-4f) || !(std::abs(tr.scale[i] - 1.0f) < 1e-4f)) {
            return false;
        }
    }
    return true;
}

/// Marks the samples of the collider_cuts() holes cNoCollisionValue. Jolt drops every triangle
/// touching a marked sample, so only samples one cell inside the rectangle are marked: the gap covers
/// the whole cells inside it (two corner half-cells stay, on the diagonal's other side). A hole less
/// than two cells wide (or off the samples) cuts nothing and is warned about (once per rebuild).
void cut_holes(std::vector<float>& samples, u32 count, const HeightfieldSource& src,
               const std::vector<ecs::TerrainHole>& cuts) {
    for (const ecs::TerrainHole& h : cuts) {
        const f32 x0 = std::ceil(h.min[0] / src.spacing) + 1.0f;
        const f32 z0 = std::ceil(h.min[1] / src.spacing) + 1.0f;
        const f32 x1 = std::min(std::floor(h.max[0] / src.spacing) - 1.0f, static_cast<f32>(src.width - 1u));
        const f32 z1 = std::min(std::floor(h.max[1] / src.spacing) - 1.0f, static_cast<f32>(src.depth - 1u));
        if (!(x0 <= x1) || !(z0 <= z1) || x1 < 0.0f || z1 < 0.0f) {
            log_warn("Terrain hole cut_collider cuts nothing: it needs two whole heightfield cells per axis on "
                     "the terrain (cell " + std::to_string(src.spacing) + " m).");
            continue;
        }
        for (u32 z = static_cast<u32>(std::max(z0, 0.0f)); z <= static_cast<u32>(z1); ++z) {
            for (u32 x = static_cast<u32>(std::max(x0, 0.0f)); x <= static_cast<u32>(x1); ++x) {
                samples[static_cast<usize>(z) * count + x] = JPH::HeightFieldShapeConstants::cNoCollisionValue;
            }
        }
    }
}

[[nodiscard]] Result<JPH::ShapeRefC> build_heightfield(const HeightfieldSource& src,
                                                       const std::vector<ecs::TerrainHole>& holes) {
    const u64 expected = u64{src.width} * src.depth;
    if (src.width < 2 || src.depth < 2 || src.heights.size() != expected || !std::isfinite(src.spacing) ||
        !(src.spacing > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Invalid heightfield dimensions or spacing.");
    }
    // Jolt needs a square sample grid that is a multiple of mBlockSize with >= 2 blocks; a power
    // of two is only faster. Rounding up to the block keeps 4097^2 at 4100^2 instead of 8192^2.
    const u32 side = std::max(src.width, src.depth);
    const u32 count = std::max((side + kBlockSize - 1u) / kBlockSize * kBlockSize, 2u * kBlockSize);
    if (count > kMaxSampleCount) {
        return make_error(ErrorCode::InvalidArgument, "Heightfield exceeds the maximum sample count.",
                          std::to_string(count));
    }
    std::vector<float> samples(static_cast<usize>(count) * count, JPH::HeightFieldShapeConstants::cNoCollisionValue);
    for (u32 z = 0; z < src.depth; ++z) {
        for (u32 x = 0; x < src.width; ++x) {
            const f32 h = src.heights[static_cast<usize>(z) * src.width + x];
            if (!std::isfinite(h)) {
                return make_error(ErrorCode::InvalidArgument, "Heightfield sample is not finite.");
            }
            samples[static_cast<usize>(z) * count + x] = h;
        }
    }
    cut_holes(samples, count, src, holes);
    JPH::HeightFieldShapeSettings settings(samples.data(), JPH::Vec3::sZero(),
                                           JPH::Vec3(src.spacing, 1.0f, src.spacing), count);
    settings.mBlockSize = kBlockSize;
    settings.mBitsPerSample = kBitsPerSample;
    const auto result = settings.Create();
    if (result.HasError()) {
        return make_error(ErrorCode::InvalidArgument, "Failed to build heightfield.",
                          std::string(result.GetError().c_str()));
    }
    return result.Get();
}

[[nodiscard]] std::vector<std::array<f32, 4>> cut_rects(const ecs::Terrain& t) {
    std::vector<std::array<f32, 4>> out;
    for (const ecs::TerrainHole& h : collider_cuts(t)) out.push_back({h.min[0], h.min[1], h.max[0], h.max[1]});
    return out;
}

} // namespace

Result<void> cook_heightfield(HeightfieldSource& source, const ecs::Terrain& terrain) {
    auto out = std::make_shared<CookedShapes>(); // registers the Jolt types first
    auto shape = build_heightfield(source, collider_cuts(terrain));
    if (!shape) return std::unexpected(shape.error());
    out->heightfield = *shape;
    out->cuts = cut_rects(terrain);
    source.cooked = std::move(out);
    return {};
}

void PhysicsWorld::set_heightfield_provider(HeightfieldProvider provider) {
    impl_->heightfield_provider = std::move(provider);
}

std::optional<Error> PhysicsWorld::Impl::sync_terrains(ecs::World& world, u32& created) {
    // Drop bodies of deleted terrains or terrains that no longer want a collider.
    std::erase_if(ecs_terrains, [&](const auto& kv) {
        const flecs::entity e(world.raw(), kv.first);
        const bool keep = e.is_alive() && e.has<ecs::Terrain>() && e.has<ecs::Transform>() &&
                          e.get<ecs::Terrain>().generate_collider;
        if (!keep) {
            remove_body(kv.second.body);
        }
        return !keep;
    });

    std::optional<Error> failure;
    const auto fail = [&](flecs::entity e, Error err) {
        if (!failure) {
            err.message += " (terrain " + std::string(e.name().c_str()) + ")";
            failure = std::move(err);
        }
    };
    world.raw().each([&](flecs::entity e, const ecs::Terrain& terrain, const ecs::Transform& tr) {
        if (!terrain.generate_collider) {
            return;
        }
        std::string signature = terrain_signature(terrain, tr);
        auto it = ecs_terrains.find(e.id());
        if (it != ecs_terrains.end()) {
            if (it->second.signature == signature) {
                return; // up to date, or a known failure with unchanged inputs
            }
            remove_body(it->second.body);
        } else {
            it = ecs_terrains.emplace(e.id(), TerrainBody{}).first;
        }
        it->second = TerrainBody{.signature = std::move(signature)};

        if (!identity_rotation_scale(tr) || !finite_v(Vec3(tr.position[0], tr.position[1], tr.position[2]))) {
            fail(e, Error{.code = ErrorCode::InvalidArgument,
                          .message = "Terrain Transform must have a finite position, no rotation and unit scale."});
            return;
        }
        if (!heightfield_provider) {
            fail(e, Error{.code = ErrorCode::InvalidArgument, .message = "No heightfield provider for terrain collider."});
            return;
        }
        const std::shared_ptr<const HeightfieldSource> source = heightfield_provider(terrain);
        if (source == nullptr) {
            fail(e, Error{.code = ErrorCode::NotFound, .message = "Terrain heightfield unavailable.",
                          .detail = terrain.heightmap});
            return;
        }
        const bool cooked = source->cooked && source->cooked->heightfield != nullptr && source->cooked->cuts == cut_rects(terrain);
        auto shape = cooked ? Result<JPH::ShapeRefC>(source->cooked->heightfield)
                            : build_heightfield(*source, collider_cuts(terrain));
        if (!shape) {
            fail(e, shape.error());
            return;
        }
        if (!std::isfinite(terrain.friction) || terrain.friction < 0.0f) {
            fail(e, Error{.code = ErrorCode::InvalidArgument, .message = "Terrain friction must be finite and >= 0."});
            return;
        }
        JPH::BodyCreationSettings settings(*shape, JPH::RVec3(tr.position[0], tr.position[1], tr.position[2]),
                                           JPH::Quat::sIdentity(), JPH::EMotionType::Static, layers::kNonMoving);
        settings.mFriction = terrain.friction;
        settings.mUserData = e.id();
        const JPH::BodyID id = system->GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
        if (id.IsInvalid()) {
            fail(e, Error{.code = ErrorCode::OutOfMemory, .message = "Jolt body limit reached."});
            return;
        }
        it->second.body = add_body_slot(id, e.id(), ShapeInfo{.kind = ShapeInfo::Kind::Mesh}, terrain.layer);
        ++created;
    });
    return failure;
}

} // namespace yr::physics
