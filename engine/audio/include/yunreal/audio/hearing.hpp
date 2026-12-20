#pragma once

// Item 196 (Phase C3): game-side hearing over the item 175 acoustic BVH. An AI "listener" asks how
// loud a gameplay noise (footstep, door, thrown prop) arrives at its position after walls, closed
// doors and edges: the same find_sound_path (box transmission with low-pass, Maekawa edge
// diffraction) the audio thread uses for voices, plus spherical spreading over the travelled path.
// Pure function of the geometry: no audio device, no audio thread, deterministic.

#include "yunreal/audio/acoustics.hpp"

namespace yr::audio {

struct SoundAttenuation {
    f32 level_db = -200.0f;       ///< heard level (dB SPL-like, source_db at 1 m minus losses)
    f32 spreading_db = 0.0f;      ///< 20 log10(path length / 1 m), >= 0
    f32 obstruction_db = 0.0f;    ///< extra loss of the dominant path (walls / diffraction), >= 0
    f32 path_length_m = 0.0f;
    Vec3 apparent_position{0.0f}; ///< where the sound seems to come from (the diffracting edge)
    bool occluded = false;        ///< direct line blocked
    bool diffracted = false;      ///< travelled around an edge
    f32 lowpass_hz = 20000.0f;
};

/// Level of a sound of `source_db` (at 1 m) emitted at `source`, heard at `listener`.
/// `geometry` may be empty (free field). `direct_only` ignores the geometry entirely (the
/// distance-only comparison path).
[[nodiscard]] SoundAttenuation query_sound_attenuation(const AcousticGeometry& geometry, const Vec3& source,
                                                       const Vec3& listener, f32 source_db,
                                                       bool direct_only = false);

} // namespace yr::audio
