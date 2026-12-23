#pragma once

// Phase G3-b: clip ids that are synthesized (or, for tier 2, generated offline) instead of read from
// the scene's assets. They work as AudioSource clips and as the waves of a SoundCue:
//   formant:<vocal preset>?seed=..&pitch=..   vocal tract model (formant.hpp)
//   sfx2:<v2 preset>?seed=..&v21=1            v2 / v2.1 recipe (sfx_v2.hpp)
//   modal:<material>?impulse=..&speed=..      modal impact; streams when used as a direct clip
//   sfxcore:<texture>[|<fallback clip>]       WAV written by scripts/sfx_core_gen.py; the fallback
//                                             plays on machines without the generated files

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <string_view>

namespace yr::audio_gen {

/// Mono PCM of such a clip. Any thread but the render callback.
[[nodiscard]] Result<audio::PcmSnapshot> render_generated_clip(std::string_view clip, u32 sample_rate);
/// %YR_SFX_CORE_DIR%, else %LOCALAPPDATA%\YunReal\sfx_core.
[[nodiscard]] std::filesystem::path core_texture_dir();

void register_clip_generators(audio::AudioEngine& engine);
void register_clip_generators(audio::Mixer& mixer); ///< a mixer without an engine (offline renders)

} // namespace yr::audio_gen
