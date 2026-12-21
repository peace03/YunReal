# Item 215 (Phase E5): yr_audio_gen (Layer 2, YR_ENABLE_AUDIO_GEN, off by default).
#  - English TTS: Kokoro-82M ONNX (Apache-2.0) + a C++ rewrite of misaki's dictionary G2P (Apache-2.0
#    data read from the model cache; unknown words are rejected, there is no espeak-ng fallback).
#  - Procedural SFX recipes (own synthesizer) and the existing yr_audio "proc:" presets.
#  - On-demand model cache (SHA-256 pinned files under %LOCALAPPDATA%\YunReal\models) and a
#    generation cache; WAV quality gate (silence, clipping, over-level, DC, clicks, tonality).
# ONNX Runtime is loaded at run time by full path (C API only, no import library).
file(GLOB YR_AUDIO_GEN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_audio_gen STATIC ${YR_AUDIO_GEN_SOURCES})
add_library(yr::audio_gen ALIAS yr_audio_gen)

target_include_directories(yr_audio_gen PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_audio_gen
    PUBLIC
        yr::core
        yr::audio
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
if(TARGET yr_onnxruntime_headers)
    target_link_libraries(yr_audio_gen PRIVATE yr_onnxruntime_headers)
    target_compile_definitions(yr_audio_gen PRIVATE YR_AUDIO_GEN_HAS_ORT=1
        "YR_ONNXRUNTIME_PACKAGE_DIR=\"${YR_ONNXRUNTIME_DIR}\"")
endif()
if(WIN32)
    # bcrypt: SHA-256 of cached model files; urlmon: on-demand model download.
    target_link_libraries(yr_audio_gen PRIVATE bcrypt urlmon)
endif()
target_compile_definitions(yr_audio_gen PUBLIC YR_HAS_AUDIO_GEN=1)
