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
# Phase 1..3 Opt-in Subsystem Dependencies (enabled per phase/worker)
# ---------------------------------------------------------------------------
# option(YR_ENABLE_RHI "Enable NVRHI + vk-bootstrap + SDL3" OFF)
#   - charles-lunarg/vk-bootstrap @ v1.4.369
#   - NVIDIA-RTX/NVRHI @ 648f745142a929a1a61c91799a3be1f6969bbcf8 (NVRHI_WITH_VULKAN=ON, NVRHI_WITH_DX12=OFF)
#   - libsdl-org/SDL @ release-3.4.20
# option(YR_ENABLE_ASSETS "Enable fastgltf + meshoptimizer + tinyexr + stb" OFF)
#   - spnda/fastgltf @ v0.9.1 / v1.0.2
#   - zeux/meshoptimizer @ v1.1
# option(YR_ENABLE_SCRIPT "Enable QuickJS-NG" OFF)
#   - quickjs-ng/quickjs @ v0.9.0
# option(YR_ENABLE_PHYSICS_ANIM_AUDIO "Enable Jolt + ozz-animation + miniaudio + FLIP" OFF)
#   - jrouwe/JoltPhysics @ v5.5.0
#   - guillaumeblanc/ozz-animation
#   - NVlabs/flip
