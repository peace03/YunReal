# Item 215 (Phase E5): yr_audio_gen (Layer 2, YR_ENABLE_AUDIO_GEN, off by default).
#  - English TTS: Kokoro-82M ONNX (Apache-2.0) + a C++ rewrite of misaki's dictionary G2P (Apache-2.0
#    data read from the model cache; unknown words are rejected, there is no espeak-ng fallback).
#  - Procedural SFX recipes (own synthesizer) and the existing yr_audio "proc:" presets.
#  - Speech cache bundle: WAV + phoneme / viseme span sidecar (item 225).
#  - On-demand model cache (SHA-256 pinned files under %LOCALAPPDATA%\YunReal\models) and a
#    generation cache; WAV quality gate (silence, clipping, over-level, DC, clicks, tonality).
# ONNX Runtime is loaded at run time by full path (C API only, no import library).
file(GLOB YR_AUDIO_GEN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

# Item 219 (Phase F1): v2 SFX material / recipe presets (small JSON files) embedded at configure time.
# Editing a preset re-runs the configure step (CMAKE_CONFIGURE_DEPENDS); at run time JSON text or a
# folder can add or replace presets (load_sfx_v2_preset_json / _dir).
file(GLOB YR_AUDIO_GEN_PRESETS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/presets/*/*.json")
list(SORT YR_AUDIO_GEN_PRESETS)
set(_yr_embed "// Generated from engine/audio_gen/presets (item 219). Do not edit.\n#include <span>\n")
string(APPEND _yr_embed "namespace yr::audio_gen::detail2 {\nstruct EmbeddedPreset { const char* path; const char* json; };\n")
string(APPEND _yr_embed "std::span<const EmbeddedPreset> embedded_presets() {\n    static const EmbeddedPreset k[] = {\n")
foreach(_yr_preset IN LISTS YR_AUDIO_GEN_PRESETS)
    file(READ "${_yr_preset}" _yr_json)
    string(LENGTH "${_yr_json}" _yr_len)
    if(_yr_len GREATER 16000)
        message(FATAL_ERROR "Preset ${_yr_preset} is over 16000 bytes (MSVC string literal limit).")
    endif()
    file(RELATIVE_PATH _yr_rel "${CMAKE_CURRENT_SOURCE_DIR}/presets" "${_yr_preset}")
    string(APPEND _yr_embed "        {\"${_yr_rel}\", R\"yrjson(${_yr_json})yrjson\"},\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_yr_preset}")
endforeach()
string(APPEND _yr_embed "    };\n    return k;\n}\n} // namespace yr::audio_gen::detail2\n")
set(_yr_embed_file "${CMAKE_CURRENT_BINARY_DIR}/sfx2_presets_embedded.cpp")
file(CONFIGURE OUTPUT "${_yr_embed_file}" CONTENT "${_yr_embed}" @ONLY)
list(APPEND YR_AUDIO_GEN_SOURCES "${_yr_embed_file}")
if(MSVC)
    # The modal kernel's AVX2 + FMA path (called only after a CPUID check).
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/src/sfx2_modal_avx2.cpp" PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
endif()

add_library(yr_audio_gen STATIC ${YR_AUDIO_GEN_SOURCES})
add_library(yr::audio_gen ALIAS yr_audio_gen)

target_include_directories(yr_audio_gen PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_audio_gen
    PUBLIC
        yr::core
        yr::audio
        yr_compiler_options
    PRIVATE
        yr::facial # item 225: forced alignment of cached speech (yr_facial depends only on yr_core)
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
