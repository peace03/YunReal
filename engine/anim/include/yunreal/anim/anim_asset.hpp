#pragma once

// Phase G3-a (engine/anim): Immutable ozz-animation v0.17 skeleton, iframe-indexed clips,
// MotionExtractor root-motion tracks, additive clips, and TrackBuilder notify tracks.

#include "yunreal/anim/anim_types.hpp"
#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/result.hpp"

#include <memory>
#include <span>
#include <string_view>

namespace yr::anim {

class AnimLibrary {
public:
    /// Builds an ozz v0.17 skeleton and runtime clips from a CharacterRig + ClipDescs.
    [[nodiscard]] static Result<std::shared_ptr<const AnimLibrary>> create(
        const animation::CharacterRig& rig,
        std::span<const animation::ClipDesc> clips,
        std::span<const NotifyWindowDesc> notifies = {},
        const AnimBuildOptions& options = {});

    /// Overload building from raw SkeletonDesc + ClipDescs (unit tests without glTF).
    [[nodiscard]] static Result<std::shared_ptr<const AnimLibrary>> create(
        const animation::SkeletonDesc& skeleton,
        std::span<const animation::ClipDesc> clips,
        std::span<const NotifyWindowDesc> notifies = {},
        const AnimBuildOptions& options = {});

    ~AnimLibrary();
    AnimLibrary(const AnimLibrary&) = delete;
    AnimLibrary& operator=(const AnimLibrary&) = delete;

    [[nodiscard]] u32 joint_count() const noexcept;
    [[nodiscard]] u32 soa_count() const noexcept;
    [[nodiscard]] u32 clip_count() const noexcept;
    [[nodiscard]] i32 find_joint(std::string_view name) const noexcept;
    [[nodiscard]] i32 find_clip(std::string_view name) const noexcept;
    [[nodiscard]] std::span<const AnimClipInfo> clip_infos() const noexcept;
    [[nodiscard]] std::span<const Mat4> rest_model_matrices() const noexcept;
    [[nodiscard]] std::span<const Mat4> inverse_bind_matrices() const noexcept;
    [[nodiscard]] std::span<const i32> parent_indices() const noexcept;
    [[nodiscard]] const AnimBuildOptions& options() const noexcept;
    [[nodiscard]] u64 total_bytes() const noexcept;
    [[nodiscard]] u32 notify_track_count(u32 clip_index) const noexcept;

    struct Impl;
    [[nodiscard]] const Impl& impl() const noexcept { return *impl_; }

private:
    AnimLibrary();
    [[nodiscard]] static Result<std::shared_ptr<const AnimLibrary>> build_impl(
        std::span<const animation::JointDesc> joints,
        std::span<const Mat4> inverse_bind,
        std::span<const animation::ClipDesc> clips,
        std::span<const NotifyWindowDesc> notifies,
        const AnimBuildOptions& options);
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::anim
