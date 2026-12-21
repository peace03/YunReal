#pragma once

// Item 215 (Phase E5): internal access to the dynamically loaded ONNX Runtime C API.

#include "yunreal/audio_gen/tts.hpp"

#ifdef YR_AUDIO_GEN_HAS_ORT
#include <onnxruntime_c_api.h>
#else
struct OrtApi;
#endif

namespace yr::audio_gen {

/// The loaded API table, or nullptr (see ensure_onnxruntime().error).
[[nodiscard]] const OrtApi* ort_api();

} // namespace yr::audio_gen
