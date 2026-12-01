#include "yunreal/animation/animation_system.hpp"

#include <ozz/animation/runtime/skeleton.h>

namespace yr::animation {

// Wave 2 (p3-anim-vfx) replaces these stubs with the real ozz-animation implementation.
struct AnimationSystem::Impl {
    ozz::animation::Skeleton* unused = nullptr;
};

namespace {
std::unexpected<Error> stub_error() {
    return make_error(ErrorCode::NotImplemented, "AnimationSystem is a Phase 3 Stage 1 stub.");
}
} // namespace

AnimationSystem::AnimationSystem() : impl_(std::make_unique<Impl>()) {}
AnimationSystem::~AnimationSystem() = default;
AnimationSystem::AnimationSystem(AnimationSystem&&) noexcept = default;
AnimationSystem& AnimationSystem::operator=(AnimationSystem&&) noexcept = default;

Result<SkeletonHandle> AnimationSystem::build_skeleton(const SkeletonDesc&) { return stub_error(); }
Result<SkeletonHandle> AnimationSystem::build_skeleton_from_gltf(const GltfSkinDesc&) { return stub_error(); }
Result<ClipHandle> AnimationSystem::build_clip(SkeletonHandle, const ClipDesc&) { return stub_error(); }
Result<std::vector<Mat4>> AnimationSystem::evaluate(SkeletonHandle, std::span<const BlendLayer>) const {
    return stub_error();
}
Result<void> AnimationSystem::sync_from_ecs(ecs::World&, f32) { return stub_error(); }

} // namespace yr::animation
