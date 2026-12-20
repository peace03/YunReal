// Item 196 (Phase C3): AI hearing bridge over the acoustic BVH (see hearing.hpp).

#include "yunreal/audio/hearing.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio {

SoundAttenuation query_sound_attenuation(const AcousticGeometry& geometry, const Vec3& source, const Vec3& listener,
                                         f32 source_db, bool direct_only) {
    SoundAttenuation out;
    if (!std::isfinite(source_db)) return out;
    // Listener -> source, exactly as the voices are traced (reciprocal for these paths).
    static const AcousticGeometry kEmpty;
    const SoundPath p = find_sound_path(direct_only ? kEmpty : geometry, listener, source);
    out.path_length_m = p.path_length_m;
    out.spreading_db = 20.0f * std::log10((std::max)(p.path_length_m, 1.0f));
    out.obstruction_db = p.gain > 1e-9f ? (std::max)(0.0f, -20.0f * std::log10(p.gain)) : 180.0f;
    out.level_db = source_db - out.spreading_db - out.obstruction_db;
    out.apparent_position = p.apparent_position;
    out.occluded = p.occluded;
    out.diffracted = p.diffracted;
    out.lowpass_hz = p.lowpass_hz;
    return out;
}

} // namespace yr::audio
