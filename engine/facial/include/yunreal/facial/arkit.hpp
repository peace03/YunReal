#pragma once

// Item 221 (Phase F2-a): the 52 ARKit face blendshape channels (Apple ARFaceAnchor order, which
// is also the Audio2Face-3D blendshape solver order). "Left" / "Right" are the character's own
// (anatomical) sides.

#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <string_view>

namespace yr::facial {

inline constexpr u32 kArkitCount = 52;

inline constexpr std::array<std::string_view, kArkitCount> kArkitNames = {
    "eyeBlinkLeft",     "eyeLookDownLeft",   "eyeLookInLeft",       "eyeLookOutLeft",     "eyeLookUpLeft",
    "eyeSquintLeft",    "eyeWideLeft",       "eyeBlinkRight",       "eyeLookDownRight",   "eyeLookInRight",
    "eyeLookOutRight",  "eyeLookUpRight",    "eyeSquintRight",      "eyeWideRight",       "jawForward",
    "jawLeft",          "jawRight",          "jawOpen",             "mouthClose",         "mouthFunnel",
    "mouthPucker",      "mouthLeft",         "mouthRight",          "mouthSmileLeft",     "mouthSmileRight",
    "mouthFrownLeft",   "mouthFrownRight",   "mouthDimpleLeft",     "mouthDimpleRight",   "mouthStretchLeft",
    "mouthStretchRight", "mouthRollLower",   "mouthRollUpper",      "mouthShrugLower",    "mouthShrugUpper",
    "mouthPressLeft",   "mouthPressRight",   "mouthLowerDownLeft",  "mouthLowerDownRight", "mouthUpperUpLeft",
    "mouthUpperUpRight", "browDownLeft",     "browDownRight",       "browInnerUp",        "browOuterUpLeft",
    "browOuterUpRight", "cheekPuff",         "cheekSquintLeft",     "cheekSquintRight",   "noseSneerLeft",
    "noseSneerRight",   "tongueOut",
};

namespace arkit {
inline constexpr u32 eyeBlinkLeft = 0, eyeLookDownLeft = 1, eyeLookInLeft = 2, eyeLookOutLeft = 3, eyeLookUpLeft = 4,
                     eyeSquintLeft = 5, eyeWideLeft = 6, eyeBlinkRight = 7, eyeLookDownRight = 8, eyeLookInRight = 9,
                     eyeLookOutRight = 10, eyeLookUpRight = 11, eyeSquintRight = 12, eyeWideRight = 13, jawForward = 14,
                     jawLeft = 15, jawRight = 16, jawOpen = 17, mouthClose = 18, mouthFunnel = 19, mouthPucker = 20,
                     mouthLeft = 21, mouthRight = 22, mouthSmileLeft = 23, mouthSmileRight = 24, mouthFrownLeft = 25,
                     mouthFrownRight = 26, mouthDimpleLeft = 27, mouthDimpleRight = 28, mouthStretchLeft = 29,
                     mouthStretchRight = 30, mouthRollLower = 31, mouthRollUpper = 32, mouthShrugLower = 33,
                     mouthShrugUpper = 34, mouthPressLeft = 35, mouthPressRight = 36, mouthLowerDownLeft = 37,
                     mouthLowerDownRight = 38, mouthUpperUpLeft = 39, mouthUpperUpRight = 40, browDownLeft = 41,
                     browDownRight = 42, browInnerUp = 43, browOuterUpLeft = 44, browOuterUpRight = 45, cheekPuff = 46,
                     cheekSquintLeft = 47, cheekSquintRight = 48, noseSneerLeft = 49, noseSneerRight = 50, tongueOut = 51;
} // namespace arkit

using ArkitWeights = std::array<f32, kArkitCount>;

[[nodiscard]] constexpr std::optional<u32> arkit_index(std::string_view name) noexcept {
    for (u32 i = 0; i < kArkitCount; ++i) {
        if (kArkitNames[i] == name) return i;
    }
    return std::nullopt;
}

/// Lower face (jaw, mouth, cheeks puff, tongue): the channels a lipsync layer owns.
[[nodiscard]] constexpr bool arkit_is_mouth(u32 i) noexcept {
    return (i >= arkit::jawForward && i <= arkit::mouthUpperUpRight) || i == arkit::cheekPuff || i == arkit::tongueOut;
}

/// Mirror channel (Left <-> Right), itself for centre channels.
[[nodiscard]] constexpr u32 arkit_mirror(u32 i) noexcept {
    if (i <= arkit::eyeWideLeft) return i + 7;
    if (i >= arkit::eyeBlinkRight && i <= arkit::eyeWideRight) return i - 7;
    switch (i) {
    case arkit::jawLeft: return arkit::jawRight;
    case arkit::jawRight: return arkit::jawLeft;
    case arkit::mouthLeft: return arkit::mouthRight;
    case arkit::mouthRight: return arkit::mouthLeft;
    case arkit::browInnerUp: return i;
    case arkit::browOuterUpLeft: return arkit::browOuterUpRight;
    case arkit::browOuterUpRight: return arkit::browOuterUpLeft;
    case arkit::cheekPuff: return i;
    case arkit::cheekSquintLeft: return arkit::cheekSquintRight;
    case arkit::cheekSquintRight: return arkit::cheekSquintLeft;
    case arkit::noseSneerLeft: return arkit::noseSneerRight;
    case arkit::noseSneerRight: return arkit::noseSneerLeft;
    default: break;
    }
    // Paired mouth channels: Left at an even offset from the first Left channel, Right right after it.
    if (i >= arkit::mouthSmileLeft && i <= arkit::mouthStretchRight) return ((i - arkit::mouthSmileLeft) % 2 == 0) ? i + 1 : i - 1;
    if (i >= arkit::mouthPressLeft && i <= arkit::mouthUpperUpRight) return ((i - arkit::mouthPressLeft) % 2 == 0) ? i + 1 : i - 1;
    if (i == arkit::browDownLeft) return arkit::browDownRight;
    if (i == arkit::browDownRight) return arkit::browDownLeft;
    return i;
}

} // namespace yr::facial
