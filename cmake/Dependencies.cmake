include_guard(GLOBAL)

if(NOT DEFINED CPM_SOURCE_CACHE OR CPM_SOURCE_CACHE STREQUAL "")
    if(WIN32 AND DEFINED ENV{LOCALAPPDATA})
        file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/YunReal/cpm-cache" _yr_default_cpm_cache)
    else()
        file(TO_CMAKE_PATH "${CMAKE_BINARY_DIR}/.cpm-cache" _yr_default_cpm_cache)
    endif()
    set(CPM_SOURCE_CACHE "${_yr_default_cpm_cache}" CACHE PATH "Shared CPM source cache")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/CPM.cmake")

# ---------------------------------------------------------------------------
# Phase 0 Core Dependencies (verified tags)
# ---------------------------------------------------------------------------

CPMAddPackage(
    NAME glm
    GITHUB_REPOSITORY g-truc/glm
    GIT_TAG 1.0.3
    OPTIONS
        "GLM_ENABLE_CXX_20 ON"
        "GLM_BUILD_TESTS OFF"
)

CPMAddPackage(
    NAME spdlog
    GITHUB_REPOSITORY gabime/spdlog
    GIT_TAG v1.17.0
    OPTIONS
        "SPDLOG_BUILD_EXAMPLE OFF"
        "SPDLOG_BUILD_TESTS OFF"
        "SPDLOG_USE_STD_FORMAT ON"
)

CPMAddPackage(
    NAME flecs
    GITHUB_REPOSITORY SanderMertens/flecs
    GIT_TAG v4.2.0
    OPTIONS
        "FLECS_STATIC ON"
        "FLECS_SHARED OFF"
        "FLECS_PIC ON"
        "FLECS_TESTS OFF"
        "FLECS_EXAMPLES OFF"
)

CPMAddPackage(
    NAME glaze
    GITHUB_REPOSITORY stephenberry/glaze
    GIT_TAG v7.3.1
    OPTIONS
        "glaze_ENABLE_AVX2 OFF"
        "BUILD_TESTING OFF"
)

CPMAddPackage(
    NAME Taskflow
    GITHUB_REPOSITORY taskflow/taskflow
    GIT_TAG v3.9.0
    OPTIONS
        "TF_BUILD_TESTS OFF"
        "TF_BUILD_EXAMPLES OFF"
        "TF_BUILD_BENCHMARKS OFF"
)

# Item 211 (Phase E1): FastNoise Lite (MIT) single-header noise. Tag v1.1.1 = commit 7ccfbc1. Only
# engine/core/src/noise.cpp includes the C++ header; shaders/third_party/FastNoiseLite.hlsl is the
# unmodified HLSL port of the same commit (checked below so the CPU and Slang copies cannot drift).
CPMAddPackage(
    NAME FastNoiseLite
    GITHUB_REPOSITORY Auburn/FastNoiseLite
    GIT_TAG 7ccfbc16eb1c932568f177d63a9ba51d89bbe516
    DOWNLOAD_ONLY YES
)
if(FastNoiseLite_ADDED AND NOT TARGET FastNoiseLite::FastNoiseLite)
    add_library(fastnoiselite_headers INTERFACE)
    add_library(FastNoiseLite::FastNoiseLite ALIAS fastnoiselite_headers)
    target_include_directories(fastnoiselite_headers SYSTEM INTERFACE "${FastNoiseLite_SOURCE_DIR}/Cpp")
    # Compared with line endings normalised (the CPM clone follows the user's core.autocrlf).
    foreach(_yr_fnl_side upstream vendored)
        if(_yr_fnl_side STREQUAL "upstream")
            file(READ "${FastNoiseLite_SOURCE_DIR}/HLSL/FastNoiseLite.hlsl" _yr_fnl_text)
        else()
            file(READ "${PROJECT_SOURCE_DIR}/shaders/third_party/FastNoiseLite.hlsl" _yr_fnl_text)
        endif()
        string(REPLACE "\r" "" _yr_fnl_text "${_yr_fnl_text}")
        string(SHA256 _yr_fnl_${_yr_fnl_side}_hlsl "${_yr_fnl_text}")
    endforeach()
    if(NOT _yr_fnl_upstream_hlsl STREQUAL _yr_fnl_vendored_hlsl)
        message(FATAL_ERROR "shaders/third_party/FastNoiseLite.hlsl differs from FastNoise Lite 7ccfbc1 HLSL/FastNoiseLite.hlsl.")
    endif()
endif()

# Item 213 (Phase E3): Transvoxel data tables (MIT, Eric Lengyel), pinned to commit 51a494f. The
# repository is a single Transvoxel.cpp holding the tables only; engine/voxel/src/transvoxel_tables.cpp
# includes it from this download (no copy in the tree). The godot_voxel copy of the tables is not used.
CPMAddPackage(
    NAME Transvoxel
    GITHUB_REPOSITORY EricLengyel/Transvoxel
    GIT_TAG 51a494f03c5b024cd153b596bcc7152eb3cc93a6
    DOWNLOAD_ONLY YES
)
if(Transvoxel_ADDED AND NOT TARGET Transvoxel::tables)
    add_library(transvoxel_tables_src INTERFACE)
    add_library(Transvoxel::tables ALIAS transvoxel_tables_src)
    target_compile_definitions(transvoxel_tables_src INTERFACE
        "YR_TRANSVOXEL_TABLES=\"${Transvoxel_SOURCE_DIR}/Transvoxel.cpp\"")
endif()

if(YR_BUILD_TESTS)
    CPMAddPackage(
        NAME Catch2
        GITHUB_REPOSITORY catchorg/Catch2
        GIT_TAG v3.9.1
        OPTIONS
            "CATCH_INSTALL_DOCS OFF"
            "CATCH_INSTALL_EXTRAS OFF"
    )
endif()

# ---------------------------------------------------------------------------
# Phase 1 Subsystem Dependencies (pre-warmed into shared CPM_SOURCE_CACHE)
# ---------------------------------------------------------------------------
if(YR_ENABLE_RHI OR YR_ENABLE_ASSETS)
    find_package(Vulkan REQUIRED)
    if(NOT TARGET Vulkan::Headers)
        add_library(Vulkan::Headers INTERFACE IMPORTED)
        set_target_properties(Vulkan::Headers PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${Vulkan_INCLUDE_DIRS}"
        )
    endif()
endif()

if(YR_ENABLE_TRACY)
    # Phase B2 profiler client (BSD-3-Clause, THIRD_PARTY_LICENSES.md). Zones are sent only while a
    # Tracy viewer is connected (TRACY_ON_DEMAND).
    CPMAddPackage(
        NAME tracy
        GITHUB_REPOSITORY wolfpld/tracy
        GIT_TAG v0.12.2
        OPTIONS
            "TRACY_ENABLE ON"
            "TRACY_ON_DEMAND ON"
            "TRACY_STATIC ON"
    )
endif()

# Phase G4-b: Crashpad (Apache-2.0) out-of-process minidumps, getsentry fork at the commit Sentry
# Native 0.17.8 pins. Built from source with mini_chromium (BSD-3), zlib (zlib), mpack (MIT) and a
# public-domain getopt. engine/crash starts it without an upload URL.
if(WIN32)
    CPMAddPackage(
        NAME crashpad
        GIT_REPOSITORY https://github.com/getsentry/crashpad.git
        GIT_TAG b4466c079d6031223049b12f481d9d32c467c235
        EXCLUDE_FROM_ALL YES
        SYSTEM YES
    )
    foreach(_yr_cp IN ITEMS crashpad_client crashpad_compat crashpad_minidump crashpad_snapshot crashpad_util
                            crashpad_handler_lib crashpad_tools crashpad_zlib crashpad_getopt crashpad_mpack
                            mini_chromium)
        if(MSVC AND TARGET ${_yr_cp})
            get_target_property(_yr_cp_type ${_yr_cp} TYPE)
            if(NOT _yr_cp_type STREQUAL "INTERFACE_LIBRARY")
                target_compile_options(${_yr_cp} PRIVATE /W0)
            endif()
        endif()
    endforeach()
endif()

if(YR_ENABLE_RHI)
    CPMAddPackage(
        NAME vk-bootstrap
        GITHUB_REPOSITORY charles-lunarg/vk-bootstrap
        GIT_TAG v1.4.369
    )

    CPMAddPackage(
        NAME nvrhi
        GITHUB_REPOSITORY NVIDIA-RTX/NVRHI
        GIT_TAG 648f745142a929a1a61c91799a3be1f6969bbcf8
        OPTIONS
            "NVRHI_WITH_VULKAN ON"
            "NVRHI_WITH_DX12 OFF"
            "NVRHI_WITH_VALIDATION ON"
            "NVRHI_BUILD_SHARED OFF"
            "NVRHI_INSTALL OFF"
            "NVRHI_FETCH_VULKAN_HEADERS OFF"
    )

    CPMAddPackage(
        NAME SDL3
        GITHUB_REPOSITORY libsdl-org/SDL
        GIT_TAG release-3.4.20
        OPTIONS
            "SDL_STATIC ON"
            "SDL_SHARED OFF"
            "SDL_TEST_LIBRARY OFF"
            "SDL_TESTS OFF"
            "SDL_EXAMPLES OFF"
    )
endif()

if(YR_ENABLE_ASSETS)
    if(DEFINED ENV{VULKAN_SDK} AND EXISTS "$ENV{VULKAN_SDK}/Include/slang/slang.h")
        file(TO_CMAKE_PATH "$ENV{VULKAN_SDK}" _yr_vk_sdk_root)
    else()
        get_filename_component(_yr_vk_sdk_root "${Vulkan_INCLUDE_DIRS}/.." ABSOLUTE)
    endif()

    find_path(YR_SLANG_INCLUDE_DIR
        NAMES slang.h
        HINTS "${_yr_vk_sdk_root}/Include/slang" "${Vulkan_INCLUDE_DIRS}/slang"
        REQUIRED
    )
    find_library(YR_SLANG_LIBRARY
        NAMES slang
        HINTS "${_yr_vk_sdk_root}/Lib"
        REQUIRED
    )
    if(NOT TARGET Vulkan::Slang)
        add_library(Vulkan::Slang INTERFACE IMPORTED)
        set_target_properties(Vulkan::Slang PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${YR_SLANG_INCLUDE_DIR}"
            INTERFACE_LINK_LIBRARIES "${YR_SLANG_LIBRARY}"
        )
    endif()

    CPMAddPackage(
        NAME fastgltf
        GITHUB_REPOSITORY spnda/fastgltf
        GIT_TAG v1.0.2
        OPTIONS
            "FASTGLTF_ENABLE_TESTS OFF"
            "FASTGLTF_ENABLE_EXAMPLES OFF"
    )

    CPMAddPackage(
        NAME meshoptimizer
        GITHUB_REPOSITORY zeux/meshoptimizer
        GIT_TAG v1.3
        OPTIONS
            "MESHOPT_BUILD_DEMO OFF"
            "MESHOPT_BUILD_TOOLS OFF"
    )

    CPMAddPackage(
        NAME stb
        GITHUB_REPOSITORY nothings/stb
        GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
        DOWNLOAD_ONLY YES
    )
    if(stb_ADDED AND NOT TARGET stb::stb)
        add_library(stb_headers INTERFACE)
        add_library(stb::stb ALIAS stb_headers)
        target_include_directories(stb_headers SYSTEM INTERFACE "${stb_SOURCE_DIR}")
    endif()

    # elalish/manifold (Apache-2.0): guaranteed-manifold mesh CSG for yr_asset's procedural
    # recipes and mechanical lint. Static, serial (no TBB), no bindings / tests / Clipper2.
    CPMAddPackage(
        NAME manifold
        GITHUB_REPOSITORY elalish/manifold
        GIT_TAG v3.5.5
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "MANIFOLD_PYBIND OFF"
            "MANIFOLD_JSBIND OFF"
            "MANIFOLD_CBIND OFF"
            "MANIFOLD_TEST OFF"
            "MANIFOLD_FUZZ OFF"
            "MANIFOLD_CROSS_SECTION OFF"
            "MANIFOLD_EXPORT OFF"
            "MANIFOLD_PAR OFF"
            "MANIFOLD_DEBUG OFF"
            "MANIFOLD_DOWNLOADS OFF"
            "MANIFOLD_STRICT OFF"
    )
    if(MSVC AND TARGET manifold)
        target_compile_options(manifold PRIVATE /W0)
    endif()

    # syoyo/tinyexr v1.0.13 (BSD-3-Clause; vendored deps/miniz MIT): Phase H-a reads Poly Haven EXR
    # HDRIs (yr_asset polyhaven_exr.cpp only). The v3 C11 rewrite (v3.5.0) does not build with MSVC
    # (safec.h syntax errors, cl.exe internal compiler error), so the last 1.x single header is used.
    CPMAddPackage(
        NAME tinyexr
        GITHUB_REPOSITORY syoyo/tinyexr
        GIT_TAG 4946b5d92e13bcc8102ac2c8efd129596a90bf75 # v1.0.13
        DOWNLOAD_ONLY YES
    )
    if(tinyexr_ADDED AND NOT TARGET yr_tinyexr)
        add_library(yr_tinyexr STATIC "${tinyexr_SOURCE_DIR}/tinyexr.cc" "${tinyexr_SOURCE_DIR}/deps/miniz/miniz.c")
        target_include_directories(yr_tinyexr SYSTEM PUBLIC "${tinyexr_SOURCE_DIR}" "${tinyexr_SOURCE_DIR}/deps/miniz")
        target_compile_options(yr_tinyexr PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/w,-w>)
    endif()

    # kmammou/v-hacd v4.1 (BSD-3-Clause, header only): Item 195 Asset Conditioner convex
    # decomposition for dynamic-body collision proxies (yr_asset asset_conditioner.cpp only).
    CPMAddPackage(
        NAME vhacd
        GITHUB_REPOSITORY kmammou/v-hacd
        GIT_TAG v4.1.0
        DOWNLOAD_ONLY YES
    )
    if(vhacd_ADDED AND NOT TARGET vhacd::vhacd)
        add_library(vhacd_headers INTERFACE)
        add_library(vhacd::vhacd ALIAS vhacd_headers)
        target_include_directories(vhacd_headers SYSTEM INTERFACE "${vhacd_SOURCE_DIR}/include")
    endif()
endif()

# ---------------------------------------------------------------------------
# Phase 2 Subsystem Dependencies (QuickJS-NG & NVIDIA FLIP)
# ---------------------------------------------------------------------------
if(YR_ENABLE_SCRIPT)
    # Item 234: Luau (MIT) sandboxed gameplay scripts; VM + compiler only.
    CPMAddPackage(
        NAME luau
        GITHUB_REPOSITORY luau-lang/luau
        GIT_TAG 0.751
        SYSTEM YES
        OPTIONS
            "LUAU_BUILD_CLI OFF"
            "LUAU_BUILD_TESTS OFF"
    )
    if(MSVC AND TARGET Luau.VM)
        foreach(_yr_luau Luau.VM Luau.Compiler Luau.Ast Luau.Bytecode Luau.Common)
            get_target_property(_yr_luau_type ${_yr_luau} TYPE)
            if(NOT _yr_luau_type STREQUAL "INTERFACE_LIBRARY")
                target_compile_options(${_yr_luau} PRIVATE /W0)
            endif()
        endforeach()
    endif()
endif()

if(YR_ENABLE_SCRIPT)
    CPMAddPackage(
        NAME quickjs
        GITHUB_REPOSITORY quickjs-ng/quickjs
        GIT_TAG v0.9.0
        OPTIONS
            "QJS_BUILD_EXAMPLES OFF"
            "QJS_BUILD_LIBC OFF"
            "BUILD_SHARED_LIBS OFF"
    )
    if(MSVC AND TARGET qjs)
        target_compile_options(qjs PRIVATE /W0)
    endif()
endif()

if(YR_ENABLE_FLIP)
    CPMAddPackage(
        NAME nvflip
        GITHUB_REPOSITORY NVlabs/flip
        GIT_TAG d3ab02a4425eb167d8a4021b382a2bafc6e6c838
        DOWNLOAD_ONLY YES
    )
    if(nvflip_ADDED AND NOT TARGET nvflip::flip)
        add_library(nvflip_headers INTERFACE)
        add_library(nvflip::flip ALIAS nvflip_headers)
        target_include_directories(nvflip_headers SYSTEM INTERFACE "${nvflip_SOURCE_DIR}/src/cpp")
    endif()
endif()

# ---------------------------------------------------------------------------
# Phase 3 Subsystem Dependencies (Jolt Physics, ozz-animation, miniaudio)
# ---------------------------------------------------------------------------
if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    CPMAddPackage(
        NAME JoltPhysics
        GITHUB_REPOSITORY jrouwe/JoltPhysics
        GIT_TAG v5.6.0
        SOURCE_SUBDIR Build
        OPTIONS
            "USE_STATIC_MSVC_RUNTIME_LIBRARY OFF"
            "CROSS_PLATFORM_DETERMINISTIC ON"
            "INTERPROCEDURAL_OPTIMIZATION OFF"
            "TARGET_UNIT_TESTS OFF"
            "TARGET_HELLO_WORLD OFF"
            "TARGET_PERFORMANCE_TESTS OFF"
            "TARGET_SAMPLES OFF"
            "TARGET_VIEWER OFF"
    )
    if(MSVC AND TARGET Jolt)
        target_compile_options(Jolt PRIVATE /W0)
    endif()

    CPMAddPackage(
        NAME ozz-animation
        GITHUB_REPOSITORY guillaumeblanc/ozz-animation
        GIT_TAG 0.17.0
        OPTIONS
            "ozz_build_tools OFF"
            "ozz_build_fbx OFF"
            "ozz_build_gltf OFF"
            "ozz_build_samples OFF"
            "ozz_build_howtos OFF"
            "ozz_build_tests OFF"
            "ozz_build_msvc_rt_dll ON"
            "BUILD_SHARED_LIBS OFF"
    )
    if(MSVC)
        foreach(_yr_ozz_target IN ITEMS ozz_base ozz_animation ozz_animation_offline)
            if(TARGET ${_yr_ozz_target})
                target_compile_options(${_yr_ozz_target} PRIVATE /W0)
            endif()
        endforeach()
    endif()

    CPMAddPackage(
        NAME miniaudio
        GITHUB_REPOSITORY mackron/miniaudio
        GIT_TAG 0.11.26
        DOWNLOAD_ONLY YES
    )
    if(miniaudio_ADDED AND NOT TARGET miniaudio::miniaudio)
        add_library(miniaudio_headers INTERFACE)
        add_library(miniaudio::miniaudio ALIAS miniaudio_headers)
        target_include_directories(miniaudio_headers SYSTEM INTERFACE "${miniaudio_SOURCE_DIR}")
    endif()

    # Item 196 (Phase C3): navigation. recastnavigation v1.6.0 (zlib) - Recast (voxel navmesh build),
    # Detour (queries), DetourCrowd (avoidance comparison); RVO2 v2.0.2 (Apache-2.0) ORCA avoidance.
    # Sources are compiled into our own static targets (no demo / tests / install rules).
    CPMAddPackage(
        NAME recastnavigation
        GITHUB_REPOSITORY recastnavigation/recastnavigation
        GIT_TAG v1.6.0
        DOWNLOAD_ONLY YES
    )
    if(recastnavigation_ADDED AND NOT TARGET yr_recast)
        file(GLOB _yr_recast_sources
            "${recastnavigation_SOURCE_DIR}/Recast/Source/*.cpp"
            "${recastnavigation_SOURCE_DIR}/Detour/Source/*.cpp"
            "${recastnavigation_SOURCE_DIR}/DetourCrowd/Source/*.cpp")
        add_library(yr_recast STATIC ${_yr_recast_sources})
        target_include_directories(yr_recast SYSTEM PUBLIC
            "${recastnavigation_SOURCE_DIR}/Recast/Include"
            "${recastnavigation_SOURCE_DIR}/Detour/Include"
            "${recastnavigation_SOURCE_DIR}/DetourCrowd/Include")
        if(MSVC)
            target_compile_options(yr_recast PRIVATE /W0)
        endif()
    endif()

    CPMAddPackage(
        NAME rvo2
        GITHUB_REPOSITORY snape/RVO2
        GIT_TAG v2.0.2
        DOWNLOAD_ONLY YES
    )
    if(rvo2_ADDED AND NOT TARGET yr_rvo2)
        file(GLOB _yr_rvo2_sources "${rvo2_SOURCE_DIR}/src/*.cpp")
        add_library(yr_rvo2 STATIC ${_yr_rvo2_sources})
        target_include_directories(yr_rvo2 SYSTEM PUBLIC "${rvo2_SOURCE_DIR}/src")
        if(MSVC)
            target_compile_options(yr_rvo2 PRIVATE /W0)
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# Phase 4 Editor Dependencies (Dear ImGui docking + ImGuizmo)
# ---------------------------------------------------------------------------
if(YR_ENABLE_EDITOR)
    # FreeType (FTL license option) rasterizes the editor font so COLRv0 color emoji (seguiemj.ttf)
    # render via ImGuiFreeTypeBuilderFlags_LoadColor. PNG/zlib/bzip2/harfbuzz/brotli are not needed
    # for COLR layers, so they are disabled (no extra dependencies).
    CPMAddPackage(
        NAME freetype
        GITHUB_REPOSITORY freetype/freetype
        GIT_TAG VER-2-13-3
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "FT_DISABLE_ZLIB ON"
            "FT_DISABLE_BZIP2 ON"
            "FT_DISABLE_PNG ON"
            "FT_DISABLE_HARFBUZZ ON"
            "FT_DISABLE_BROTLI ON"
    )
    CPMAddPackage(
        NAME imgui
        GITHUB_REPOSITORY ocornut/imgui
        GIT_TAG v1.93.1-docking
        DOWNLOAD_ONLY YES
    )
    if(imgui_ADDED AND NOT TARGET imgui::imgui)
        add_library(imgui STATIC
            "${imgui_SOURCE_DIR}/imgui.cpp"
            "${imgui_SOURCE_DIR}/imgui_draw.cpp"
            "${imgui_SOURCE_DIR}/imgui_tables.cpp"
            "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
            "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
            "${imgui_SOURCE_DIR}/misc/freetype/imgui_freetype.cpp"
        )
        add_library(imgui::imgui ALIAS imgui)
        target_include_directories(imgui
            PRIVATE
                "${imgui_SOURCE_DIR}"
                "${imgui_SOURCE_DIR}/backends"
            SYSTEM INTERFACE
                "${imgui_SOURCE_DIR}"
                "${imgui_SOURCE_DIR}/backends"
        )
        # 32-bit ImWchar: code points above U+FFFF (emoji) survive text input instead of U+FFFD.
        target_compile_definitions(imgui PUBLIC IMGUI_USE_WCHAR32)
        # FreeType font loader; imgui_freetype.h is reachable through the include dir below.
        target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_FREETYPE)
        target_include_directories(imgui PUBLIC "${imgui_SOURCE_DIR}/misc/freetype")
        target_link_libraries(imgui PUBLIC freetype)
        if(TARGET SDL3::SDL3-static)
            target_link_libraries(imgui PUBLIC SDL3::SDL3-static)
        endif()
        if(MSVC)
            target_compile_options(imgui PRIVATE /W0)
        endif()
    endif()

    # Phase G2-a: BrutPitt/imGuIZMO.quat v4.0 (BSD-2-Clause, THIRD_PARTY_LICENSES.md) for the
    # lightweight in-game edit/debug overlay quaternion orientation & light-direction gizmo.
    CPMAddPackage(
        NAME imguizmo_quat
        GITHUB_REPOSITORY BrutPitt/imGuIZMO.quat
        GIT_TAG v4.0
        DOWNLOAD_ONLY YES
    )
    if(imguizmo_quat_ADDED AND NOT TARGET imguizmo_quat::imguizmo_quat)
        add_library(imguizmo_quat STATIC
            "${imguizmo_quat_SOURCE_DIR}/imguizmo_quat/imguizmo_quat.cpp"
        )
        add_library(imguizmo_quat::imguizmo_quat ALIAS imguizmo_quat)
        target_include_directories(imguizmo_quat
            PRIVATE
                "${imguizmo_quat_SOURCE_DIR}/imguizmo_quat"
            SYSTEM INTERFACE
                "${imguizmo_quat_SOURCE_DIR}/imguizmo_quat"
        )
        target_compile_definitions(imguizmo_quat PUBLIC
            IMGUIZMO_USES_GLM
            VGIZMO_USES_GLM
            IMGUIZMO_IMGUI_FOLDER=
        )
        target_link_libraries(imguizmo_quat PUBLIC imgui::imgui glm::glm)
        if(MSVC)
            target_compile_options(imguizmo_quat PRIVATE /W0 /WX-)
        endif()
    endif()

    CPMAddPackage(
        NAME imguizmo
        GITHUB_REPOSITORY CedricGuillemet/ImGuizmo
        GIT_TAG 5b473bc30438dc128520b90b688745bca85c4a91
        DOWNLOAD_ONLY YES
    )
    if(imguizmo_ADDED AND NOT TARGET imguizmo::imguizmo)
        if(EXISTS "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp")
            set(_yr_imguizmo_dir "${imguizmo_SOURCE_DIR}/src")
        else()
            set(_yr_imguizmo_dir "${imguizmo_SOURCE_DIR}")
        endif()
        add_library(imguizmo STATIC
            "${_yr_imguizmo_dir}/ImGuizmo.cpp"
        )
        add_library(imguizmo::imguizmo ALIAS imguizmo)
        target_include_directories(imguizmo
            PRIVATE
                "${_yr_imguizmo_dir}"
            SYSTEM INTERFACE
                "${_yr_imguizmo_dir}"
        )
        target_link_libraries(imguizmo PUBLIC imgui::imgui)
        if(MSVC)
            target_compile_options(imguizmo PRIVATE /W0)
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# Item 214 (Phase E4): Effekseer runtime spike (MIT, THIRD_PARTY_LICENSES.md). Off by default: the
# default build compiles no Effekseer code. The official C++ runtime package of release 1808 is
# pinned by SHA-256; only Effekseer core + EffekseerRendererCommon/LLGI/Vulkan + LLGI are built
# (no glslang: the LLGI shader compiler and Effekseer custom-material compilation stay off, the
# renderer uses its precompiled SPIR-V). Samples in the package are not used.
# ---------------------------------------------------------------------------
option(YR_ENABLE_EFFEKSEER "Build the Effekseer Vulkan runtime spike (item 214, MIT)" OFF)
function(yr_add_effekseer)
    CPMAddPackage(
        NAME Effekseer
        URL https://github.com/effekseer/Effekseer/releases/download/1808/EffekseerForCpp1.80.8.zip
        URL_HASH SHA256=4206c2b3704fee9f84331e18c7f80d061f7989910b1fada82c7857b2b5efc035
        DOWNLOAD_ONLY YES
    )
    if(NOT Effekseer_ADDED OR TARGET EffekseerRendererVulkan)
        return()
    endif()
    # Function scope: these switches reach Effekseer's CMake files only.
    set(BUILD_VULKAN ON)
    set(BUILD_VULKAN_COMPILER OFF)
    set(BUILD_DX9 OFF)
    set(BUILD_DX11 OFF)
    set(BUILD_DX12 OFF)
    set(BUILD_GL OFF)
    set(BUILD_METAL OFF)
    set(BUILD_WEBGPU OFF)
    set(BUILD_TEST OFF)
    set(BUILD_EXAMPLE OFF)
    set(BUILD_VIEWER OFF)
    set(BUILD_EDITOR OFF)
    set(USE_XAUDIO2 OFF)
    set(USE_DSOUND OFF)
    set(USE_OPENAL OFF)
    set(USE_OSM OFF)
    set(USE_MSVC_RUNTIME_LIBRARY_DLL ON)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    list(APPEND CMAKE_MODULE_PATH "${Effekseer_SOURCE_DIR}/cmake")
    include(FilterFolder)
    add_subdirectory("${Effekseer_SOURCE_DIR}/src" "${CMAKE_BINARY_DIR}/_deps/effekseer-build" EXCLUDE_FROM_ALL SYSTEM)
    foreach(_yr_efk_target Effekseer EffekseerRendererCommon EffekseerRendererLLGI EffekseerRendererVulkan LLGI)
        if(MSVC)
            target_compile_options(${_yr_efk_target} PRIVATE /W0 /WX-)
        endif()
    endforeach()
    add_library(yr_effekseer INTERFACE)
    add_library(yr::effekseer ALIAS yr_effekseer)
    target_link_libraries(yr_effekseer INTERFACE EffekseerRendererVulkan)
    # The integration (engine/render/vfx) also includes LLGI / EffekseerRendererLLGI internals to
    # set reversed-Z depth testing, which the Vulkan Create() does not expose.
    target_include_directories(yr_effekseer SYSTEM INTERFACE
        "${Effekseer_SOURCE_DIR}/src/Effekseer"
        "${Effekseer_SOURCE_DIR}/src/EffekseerRendererCommon"
        "${Effekseer_SOURCE_DIR}/src/EffekseerRendererLLGI"
        "${Effekseer_SOURCE_DIR}/src/EffekseerRendererVulkan"
        "${Effekseer_SOURCE_DIR}/src/3rdParty/LLGI/src")
    target_compile_definitions(yr_effekseer INTERFACE YR_HAS_EFFEKSEER=1)
endfunction()
if(YR_ENABLE_EFFEKSEER AND YR_ENABLE_RHI)
    yr_add_effekseer()
endif()

# ---------------------------------------------------------------------------
# Item 215 (Phase E5): ONNX Runtime for yr_audio_gen (MIT, THIRD_PARTY_LICENSES.md; the package's
# ThirdPartyNotices.txt ships next to the DLL). Off by default: the default build has no audio_gen
# code, no DLL and no MCP tool. The official prebuilt Windows x64 package is pinned by SHA-256 and
# used through its C API only. yr_audio_gen loads onnxruntime.dll by full path at run time (never
# from the DLL search path, so a different C:\Windows\System32\onnxruntime.dll cannot be picked up),
# hence there is no import library link here.
# ---------------------------------------------------------------------------
option(YR_ENABLE_STEAM_AUDIO "Build Steam Audio 4.8.1 from source: HRTF, simulated and baked reverb (Phase G3-b)" OFF)
if(YR_ENABLE_STEAM_AUDIO AND YR_ENABLE_PHASE3_SUBSYSTEMS)
    include("${CMAKE_CURRENT_LIST_DIR}/SteamAudio.cmake")
endif()

option(YR_ENABLE_AUDIO_GEN "Build yr_audio_gen: ONNX Runtime TTS, procedural SFX, WAV gate (item 215)" OFF)
function(yr_add_onnxruntime)
    if(NOT WIN32)
        message(WARNING "YR_ENABLE_AUDIO_GEN: only the Windows x64 ONNX Runtime package is pinned.")
        return()
    endif()
    CPMAddPackage(
        NAME onnxruntime
        URL https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-win-x64-1.32.0.zip
        URL_HASH SHA256=aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127
        DOWNLOAD_ONLY YES
    )
    if(NOT onnxruntime_ADDED OR TARGET yr_onnxruntime_headers)
        return()
    endif()
    add_library(yr_onnxruntime_headers INTERFACE)
    target_include_directories(yr_onnxruntime_headers SYSTEM INTERFACE "${onnxruntime_SOURCE_DIR}/include")
    set(YR_ONNXRUNTIME_DIR "${onnxruntime_SOURCE_DIR}" CACHE INTERNAL "Unpacked ONNX Runtime package (item 215)")
endfunction()
if(YR_ENABLE_AUDIO_GEN)
    yr_add_onnxruntime()
endif()

# ---------------------------------------------------------------------------
# Item 235 (Phase G1-b): RmlUi 6.3 (MIT, THIRD_PARTY_LICENSES.md) for frontend UI.
# Built static with RMLUI_FONT_ENGINE=none (zero FreeType dependency; engine/ui supplies a
# custom Rml::FontEngineInterface backed by yr::asset MSDF + stb_truetype, all MIT),
# RMLUI_THIRDPARTY_CONTAINERS=OFF (STL containers only), no Lua/SVG/Lottie/samples/tests.
# ---------------------------------------------------------------------------
option(YR_ENABLE_UI "Build yr_ui (RmlUi 6.3 MIT + MSDF) and yr_flow (item 235)" ON)
if(YR_ENABLE_UI)
    CPMAddPackage(
        NAME RmlUi
        GITHUB_REPOSITORY mikke89/RmlUi
        GIT_TAG 6.3
        OPTIONS
            "BUILD_SHARED_LIBS OFF"
            "RMLUI_FONT_ENGINE none"
            "RMLUI_THIRDPARTY_CONTAINERS OFF"
            "RMLUI_PRECOMPILED_HEADERS OFF"
            "RMLUI_SAMPLES OFF"
            "RMLUI_TESTS OFF"
            "RMLUI_LUA_BINDINGS OFF"
            "RMLUI_SVG_PLUGIN OFF"
            "RMLUI_LOTTIE_PLUGIN OFF"
            "RMLUI_TRACY_PROFILING OFF"
    )
    if(MSVC)
        foreach(_yr_rmlui_target IN ITEMS rmlui_core rmlui_debugger)
            if(TARGET ${_yr_rmlui_target})
                target_compile_options(${_yr_rmlui_target} PRIVATE /W0 /WX-)
            endif()
        endforeach()
    endif()
endif()

# ---------------------------------------------------------------------------
# Phase G4-a: VFS .pak dependencies — Zstd >= 1.6.0 (BSD-3-Clause, CVE-2026-124851),
# NVIDIA/libdeflate (MIT + Apache-2.0, GDeflate 1.0 codec), Monocypher 4.0.3 (BSD-2 / CC0,
# Ed25519 manifest signatures + BLAKE2b-256 content digests).
# ---------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/CheckZstdVersion.cmake")

CPMAddPackage(
    NAME zstd
    GITHUB_REPOSITORY facebook/zstd
    GIT_TAG v1.6.0
    SOURCE_SUBDIR build/cmake
    OPTIONS
        "ZSTD_BUILD_STATIC ON"
        "ZSTD_BUILD_SHARED OFF"
        "ZSTD_BUILD_PROGRAMS OFF"
        "ZSTD_BUILD_TESTS OFF"
        "ZSTD_BUILD_CONTRIB OFF"
        "ZSTD_LEGACY_SUPPORT OFF"
        "ZSTD_MULTITHREAD_SUPPORT ON"
)
if(zstd_ADDED)
    yr_check_zstd_version("${zstd_SOURCE_DIR}/lib/zstd.h")
    message(STATUS "YunReal VFS: Zstd ${YR_ZSTD_DETECTED_VERSION} verified (>= 1.6.0, CVE-2026-124851)")
    if(MSVC AND TARGET libzstd_static)
        target_compile_options(libzstd_static PRIVATE /W0 /WX-)
    endif()
endif()

CPMAddPackage(
    NAME libdeflate_gdeflate
    GITHUB_REPOSITORY NVIDIA/libdeflate
    GIT_TAG 8ba9502fb30d2bf728592d121f0d402e40c8cb05
    DOWNLOAD_ONLY YES
)
if(libdeflate_gdeflate_ADDED AND NOT TARGET yr_libdeflate_gdeflate)
    set(_yr_libdeflate_dir "${libdeflate_gdeflate_SOURCE_DIR}")
    set(_yr_libdeflate_sources
        "${_yr_libdeflate_dir}/lib/adler32.c"
        "${_yr_libdeflate_dir}/lib/crc32.c"
        "${_yr_libdeflate_dir}/lib/deflate_compress.c"
        "${_yr_libdeflate_dir}/lib/deflate_decompress.c"
        "${_yr_libdeflate_dir}/lib/gdeflate_compress.c"
        "${_yr_libdeflate_dir}/lib/gdeflate_decompress.c"
        "${_yr_libdeflate_dir}/lib/gzip_compress.c"
        "${_yr_libdeflate_dir}/lib/gzip_decompress.c"
        "${_yr_libdeflate_dir}/lib/utils.c"
        "${_yr_libdeflate_dir}/lib/zlib_compress.c"
        "${_yr_libdeflate_dir}/lib/zlib_decompress.c"
        "${_yr_libdeflate_dir}/lib/x86/cpu_features.c"
    )
    add_library(yr_libdeflate_gdeflate STATIC ${_yr_libdeflate_sources})
    add_library(yr::libdeflate_gdeflate ALIAS yr_libdeflate_gdeflate)
    target_include_directories(yr_libdeflate_gdeflate
        PRIVATE "${_yr_libdeflate_dir}" "${_yr_libdeflate_dir}/lib"
        SYSTEM INTERFACE "${_yr_libdeflate_dir}"
    )
    if(MSVC)
        target_compile_options(yr_libdeflate_gdeflate PRIVATE /W0 /WX-)
    endif()
endif()

CPMAddPackage(
    NAME monocypher
    GITHUB_REPOSITORY LoupVaillant/Monocypher
    GIT_TAG 4.0.3
    DOWNLOAD_ONLY YES
)
if(monocypher_ADDED AND NOT TARGET yr_monocypher)
    add_library(yr_monocypher STATIC
        "${monocypher_SOURCE_DIR}/src/monocypher.c"
        "${monocypher_SOURCE_DIR}/src/optional/monocypher-ed25519.c"
    )
    add_library(yr::monocypher ALIAS yr_monocypher)
    target_include_directories(yr_monocypher
        PRIVATE "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional"
        SYSTEM INTERFACE "${monocypher_SOURCE_DIR}/src" "${monocypher_SOURCE_DIR}/src/optional"
    )
    if(MSVC)
        target_compile_options(yr_monocypher PRIVATE /W0 /WX-)
    endif()
endif()
