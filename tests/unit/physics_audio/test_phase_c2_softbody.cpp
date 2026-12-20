// Item 195 (Phase C2): XPBD cable vs Jolt's built-in SoftBody rope (same rest length, segments,
// pinned ends, gravity, iterations). Prints step cost, worst stretch and resting vertex speed so
// the cable solver choice is backed by numbers (docs/experiments/phase_c2/LOG.md).
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/xpbd_cable.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Jolt.h>

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/SoftBody/SoftBodyCreationSettings.h>
#include <Jolt/Physics/SoftBody/SoftBodyMotionProperties.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>

using namespace yr;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;
constexpr u32 kSegments = 24;
constexpr f32 kLength = 2.0f;

class Bp final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override { return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(l)); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "L"; }
#endif
};
class ObjBp final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer l, JPH::BroadPhaseLayer bp) const override {
        return l == 1 || static_cast<JPH::BroadPhaseLayer::Type>(bp) == 1;
    }
};
class Pair final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return a == 1 || b == 1; }
};

struct RopeResult {
    f64 step_ms = 0.0;
    f32 stretch = 0.0f;
    f32 rest_rms = 0.0f;
};

RopeResult run_jolt(bool with_rope) {
    Bp bp;
    ObjBp obp;
    Pair pair;
    JPH::PhysicsSystem sys;
    sys.Init(256, 0, 256, 256, bp, obp, pair);
    JPH::TempAllocatorImpl temp(8u << 20);
    JPH::JobSystemSingleThreaded jobs(JPH::cMaxPhysicsJobs);
    JPH::BodyInterface& bi = sys.GetBodyInterface();
    bi.CreateAndAddBody(JPH::BodyCreationSettings(new JPH::BoxShape(JPH::Vec3(5, 0.5f, 5)), JPH::RVec3(0, -0.5f, 0),
                                                  JPH::Quat::sIdentity(), JPH::EMotionType::Static, 0),
                        JPH::EActivation::DontActivate);
    JPH::BodyID rope;
    if (with_rope) {
        JPH::Ref<JPH::SoftBodySharedSettings> s = new JPH::SoftBodySharedSettings;
        const f32 rest = kLength / kSegments;
        for (u32 i = 0; i <= kSegments; ++i) {
            const f32 t = static_cast<f32>(i) / kSegments;
            JPH::SoftBodySharedSettings::Vertex v;
            v.mPosition = JPH::Float3(1.6f * t, 2.0f - 4.0f * 0.4f * t * (1 - t), 0);
            v.mInvMass = (i == 0 || i == kSegments) ? 0.0f : 1.0f / (0.3f * rest);
            s->mVertices.push_back(v);
        }
        for (u32 i = 0; i < kSegments; ++i) s->mEdgeConstraints.emplace_back(i, i + 1, 0.0f);
        for (u32 i = 0; i + 2 <= kSegments; ++i) s->mEdgeConstraints.emplace_back(i, i + 2, 0.5f);
        s->CalculateEdgeLengths();
        for (u32 i = 0; i < kSegments; ++i) s->mEdgeConstraints[i].mRestLength = rest;
        for (u32 i = kSegments; i < s->mEdgeConstraints.size(); ++i) s->mEdgeConstraints[i].mRestLength = 2.0f * rest;
        s->Optimize();
        JPH::SoftBodyCreationSettings cs(s, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), 1);
        cs.mNumIterations = 6;
        cs.mVertexRadius = 0.012f;
        cs.mLinearDamping = 0.4f;
        rope = bi.CreateAndAddSoftBody(cs, JPH::EActivation::Activate);
    }
    RopeResult r;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 600; ++i) sys.Update(kDt, 1, &temp, &jobs);
    r.step_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() / 600.0;
    if (with_rope) {
        const JPH::BodyLockRead lock(sys.GetBodyLockInterface(), rope);
        REQUIRE(lock.Succeeded());
        const auto* mp = static_cast<const JPH::SoftBodyMotionProperties*>(lock.GetBody().GetMotionProperties());
        const auto& vs = mp->GetVertices();
        // Optimize() may reorder vertices: measure the constraint edges, not index neighbours.
        for (const auto& e : mp->GetSettings()->mEdgeConstraints) {
            if (e.mRestLength > 1.5f * kLength / kSegments) continue;
            const f32 l = (vs[e.mVertex[0]].mPosition - vs[e.mVertex[1]].mPosition).Length();
            r.stretch = (std::max)(r.stretch, l / e.mRestLength - 1.0f);
        }
        f32 sum = 0.0f;
        u32 n = 0;
        for (const auto& v : vs) {
            if (v.mInvMass <= 0.0f) continue;
            sum += v.mVelocity.LengthSq();
            ++n;
        }
        r.rest_rms = n > 0 ? std::sqrt(sum / static_cast<f32>(n)) : 0.0f;
    }
    return r;
}

} // namespace

TEST_CASE("XPBD cable vs Jolt SoftBody rope", "[physics][c2][cable][softbody]") {
    physics::PhysicsWorld keep_jolt_registered; // owns the Jolt factory / type registration
    REQUIRE(keep_jolt_registered.initialize().has_value());
    const RopeResult base = run_jolt(false);
    const RopeResult soft = run_jolt(true);

    physics_interact::XpbdCable c;
    c.reset({.segments = kSegments, .length_m = kLength, .substeps = 6, .sleep_steps = 0}, Vec3(0, 2, 0), Vec3(1.6f, 2, 0));
    physics_interact::XpbdCableStats st{};
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 600; ++i) st = c.step(kDt, Vec3(0, 2, 0), Vec3(1.6f, 2, 0));
    const f64 xpbd_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count() / 600.0;

    std::printf("C2METRIC rope jolt_softbody_ms=%.4f (update %.4f - empty %.4f) stretch=%.5f rest_rms=%.6f\n",
                soft.step_ms - base.step_ms, soft.step_ms, base.step_ms, soft.stretch, soft.rest_rms);
    std::printf("C2METRIC rope xpbd_ms=%.4f stretch=%.5f rest_rms=%.6f (no collision, no sleep)\n", xpbd_ms,
                st.max_stretch, st.rms_speed);
    CHECK(soft.stretch < 0.1f);
    CHECK(st.max_stretch < 0.02f);
}
