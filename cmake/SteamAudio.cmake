# Phase G3-b: Steam Audio v4.8.1 core (Apache-2.0) as a static library, YR_ENABLE_STEAM_AUDIO only.
#
# The official phonon.dll contains Intel IPP (Intel Simplified Software License, not an open-source
# license), so the core is compiled here from source with PFFFT (BSD-like) instead, and without
# Embree, Radeon Rays, TrueAudio Next, MKL and SOFA loading. The only other dependency is FlatBuffers
# (Apache-2.0; its flatc compiler runs at build time). The embedded default HRTF is CIPIC subject 124
# ((c) 2001 The Regents of the University of California, any use with notice; THIRD_PARTY_LICENSES.md).
include_guard(GLOBAL)

CPMAddPackage(
    NAME flatbuffers
    GITHUB_REPOSITORY google/flatbuffers
    GIT_TAG v1.12.0
    DOWNLOAD_ONLY YES
)
CPMAddPackage(
    NAME pffft
    GITHUB_REPOSITORY marton78/pffft
    GIT_TAG e0bf595c98ded55cc457a371c1b29c8cab552628
    DOWNLOAD_ONLY YES
)
CPMAddPackage(
    NAME steam-audio
    GITHUB_REPOSITORY ValveSoftware/steam-audio
    GIT_TAG v4.8.1
    DOWNLOAD_ONLY YES
)

set(_yr_ipl "${steam-audio_SOURCE_DIR}/core/src/core")
set(_yr_ipl_gen "${CMAKE_BINARY_DIR}/steam_audio")
file(MAKE_DIRECTORY "${_yr_ipl_gen}")

# flatc: only the C++ generator is used, but its driver links every generator.
file(GLOB _yr_flatc_sources
    "${flatbuffers_SOURCE_DIR}/src/idl_gen_*.cpp" "${flatbuffers_SOURCE_DIR}/src/idl_parser.cpp"
    "${flatbuffers_SOURCE_DIR}/src/reflection.cpp" "${flatbuffers_SOURCE_DIR}/src/util.cpp"
    "${flatbuffers_SOURCE_DIR}/src/code_generators.cpp" "${flatbuffers_SOURCE_DIR}/src/flatc.cpp"
    "${flatbuffers_SOURCE_DIR}/src/flatc_main.cpp")
list(FILTER _yr_flatc_sources EXCLUDE REGEX "idl_gen_grpc")
file(GLOB _yr_flatc_grpc "${flatbuffers_SOURCE_DIR}/grpc/src/compiler/*_generator.cc")
add_executable(yr_flatc EXCLUDE_FROM_ALL ${_yr_flatc_sources} "${flatbuffers_SOURCE_DIR}/src/idl_gen_grpc.cpp" ${_yr_flatc_grpc})
target_include_directories(yr_flatc SYSTEM PRIVATE "${flatbuffers_SOURCE_DIR}/include" "${flatbuffers_SOURCE_DIR}/grpc")

function(_yr_ipl_version)
    set(PROJECT_VERSION_MAJOR 4)
    set(PROJECT_VERSION_MINOR 8)
    set(PROJECT_VERSION_PATCH 1)
    configure_file("${_yr_ipl}/phonon_version.h.in" "${_yr_ipl_gen}/phonon_version.h")
endfunction()
_yr_ipl_version()

set(_yr_ipl_fbs)
foreach(_yr_f vector sphere triangle mesh material static_mesh scene energy_field reverb baked_reflection_data
              path_visibility path_data probe_batch)
    add_custom_command(
        OUTPUT "${_yr_ipl_gen}/${_yr_f}.fbs.h"
        DEPENDS "${_yr_ipl}/${_yr_f}.fbs" yr_flatc
        COMMAND yr_flatc --cpp --scoped-enums --filename-suffix .fbs -o "${_yr_ipl_gen}/" "${_yr_ipl}/${_yr_f}.fbs"
        VERBATIM)
    list(APPEND _yr_ipl_fbs "${_yr_ipl_gen}/${_yr_f}.fbs.h")
endforeach()

file(GLOB _yr_ipl_sources "${_yr_ipl}/*.cpp" "${_yr_ipl}/sh/spherical_harmonics.cc")
list(FILTER _yr_ipl_sources EXCLUDE REGEX
    "/(embree_|opencl_|radeonrays_|tan_|ipp_|ffts_|vdsp_|sofa_|hrtf2sh|octree_probes|pch\\.cpp)")

# Upstream bug: the unaligned branch of ArrayMath::multiplyAccumulate reads its accumulator with an aligned load.
# IPP builds never get there; with PFFFT the second Ambisonics channel is unaligned and optimized code faults.
set(_yr_bad "y = float4::add(y, float4::load(&outData[i]))")
file(READ "${_yr_ipl}/array_math.cpp" _yr_src)
string(REPLACE "${_yr_bad}" "y = float4::add(y, float4::loadu(&outData[i]))" _yr_fixed "${_yr_src}")
if(_yr_fixed STREQUAL _yr_src)
    message(FATAL_ERROR "SteamAudio.cmake: array_math.cpp changed upstream; check whether the load fix is still needed.")
endif()
file(CONFIGURE OUTPUT "${_yr_ipl_gen}/array_math_yr.cpp" @ONLY
     CONTENT "// Modified by YunReal (Phase G3-b): multiplyAccumulate loads its accumulator unaligned.\n${_yr_fixed}")
list(FILTER _yr_ipl_sources EXCLUDE REGEX "/array_math\\.cpp$")
list(APPEND _yr_ipl_sources "${_yr_ipl_gen}/array_math_yr.cpp")

add_library(yr_phonon STATIC ${_yr_ipl_sources} ${_yr_ipl_fbs}
    "${pffft_SOURCE_DIR}/pffft.c" "${pffft_SOURCE_DIR}/pffft_common.c")
target_include_directories(yr_phonon SYSTEM
    PUBLIC "${_yr_ipl}" "${_yr_ipl_gen}"
    PRIVATE "${CMAKE_CURRENT_LIST_DIR}/steam_audio" "${flatbuffers_SOURCE_DIR}/include"
            "${pffft_SOURCE_DIR}")
target_compile_definitions(yr_phonon PRIVATE
    STEAMAUDIO_BUILDING_CORE IPL_OS_WINDOWS IPL_CPU_X64 IPL_ENABLE_FLOAT8 IPL_DISABLE_SOFA
    WIN32 WINDOWS UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX
    _DISABLE_EXTENDED_ALIGNED_STORAGE _USE_MATH_DEFINES _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS)
target_compile_features(yr_phonon PRIVATE cxx_std_17)
set_target_properties(yr_phonon PROPERTIES CXX_STANDARD 17)
target_precompile_headers(yr_phonon PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${_yr_ipl}/pch.h>")
target_compile_options(yr_phonon PRIVATE /W0 /EHsc)
set_source_files_properties("${_yr_ipl}/float8_iir.cpp" "${_yr_ipl}/float8_delay.cpp" "${_yr_ipl}/float8_reverb_effect.cpp"
    PROPERTIES COMPILE_OPTIONS "/arch:AVX" SKIP_PRECOMPILE_HEADERS ON)
target_link_libraries(yr_phonon PRIVATE delayimp)
add_library(yr::phonon ALIAS yr_phonon)
