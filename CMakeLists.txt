cmake_minimum_required(VERSION 3.28)

project(YunReal
    VERSION 0.1.0
    DESCRIPTION "AI-Native AAA Game Engine"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8)
endif()

option(YR_BUILD_TESTS "Build YunReal unit and contract tests" ON)
option(YR_ENABLE_RHI "Enable full Vulkan/NVRHI backend (Phase 1)" ON)
option(YR_ENABLE_ASSETS "Enable glTF/Slang/meshoptimizer asset pipeline (Phase 1)" ON)
option(YR_ENABLE_SCRIPT "Enable QuickJS-NG TypeScript runtime (Phase 2)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(CompilerOptions)
include(Dependencies)

# Layer 0: Foundation
add_subdirectory(engine/core)

# Layer 1: Core Infrastructure
add_subdirectory(engine/platform)
add_subdirectory(engine/rhi)
add_subdirectory(engine/ecs)

# Layer 2: AAA Subsystems
add_subdirectory(engine/asset)

# Layer 4: AI Bridge & Apps
add_subdirectory(engine/ai_bridge)
add_subdirectory(apps/yunreal_cli)

if(YR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
