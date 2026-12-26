cmake_minimum_required(VERSION 3.28)

project(YunReal
    VERSION 0.1.0
    DESCRIPTION "AI-Native AAA Game Engine"
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_options(/utf-8)
endif()

option(YR_BUILD_TESTS "Build YunReal unit and contract tests" ON)
option(YR_ENABLE_RHI "Enable full Vulkan/NVRHI backend (Phase 1)" ON)
option(YR_ENABLE_ASSETS "Enable glTF/Slang/meshoptimizer asset pipeline (Phase 1)" ON)
option(YR_ENABLE_SCRIPT "Enable QuickJS-NG TypeScript runtime (Phase 2)" ON)
option(YR_ENABLE_FLIP "Enable NVIDIA FLIP visual diff evaluator (Phase 2)" ON)
option(YR_ENABLE_PHASE3_SUBSYSTEMS "Enable Phase 3 Physics/Animation/Audio/Meshlet/RT/VFX subsystems" ON)
option(YR_ENABLE_EDITOR "Enable Dear ImGui + ImGuizmo Editor and Player apps (Phase 4)" ON)
option(YR_ENABLE_TRACY "Send YR_PROFILE_SCOPE zones to the Tracy profiler (Phase B2, BSD-3)" OFF)
option(YR_ENABLE_COMBAT "Build the optional combat / action / RPG genre module engine/combat (Phase I-2)" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Before any target, third-party ones included: compiler launcher, debug info format, link flags.
include(BuildCache)
include(CompilerOptions)
include(Dependencies)
include(RuntimeDlls)

# Executables that take paths on the command line (apps, crash handler) run with a UTF-8 process code
# page, so argv, std::filesystem and CRT file functions agree on non-ASCII (e.g. Korean) paths.
set(YR_UTF8_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/yr_utf8.manifest")

# Layer 0: Foundation
add_subdirectory(engine/core)
add_subdirectory(engine/crash)     # Phase G4-b

# Layer 1: Core Infrastructure
add_subdirectory(engine/platform)
add_subdirectory(engine/rhi)
add_subdirectory(engine/ecs)
add_subdirectory(engine/coro)      # item 221
add_subdirectory(engine/inspector) # item 229
add_subdirectory(engine/hot_reload) # Phase G2-b

# Layer 2: AAA Subsystems
add_subdirectory(engine/vfs)       # Phase G4-a: VFS .pak packaging (Zstd 1.6.0 + GDeflate GPU)
add_subdirectory(engine/asset)
add_subdirectory(engine/render)
if(YR_ENABLE_UI)
    add_subdirectory(engine/ui)    # item 235
endif()
add_subdirectory(engine/forensics) # item 205
add_subdirectory(engine/narrative) # item 208
add_subdirectory(engine/camera) # Phase K
add_subdirectory(engine/sequencer) # item 239
add_subdirectory(engine/voxel)     # item 213
add_subdirectory(engine/facial)    # item 221
add_subdirectory(engine/level_gen) # item 229
add_subdirectory(engine/prefab)    # Phase G2-a
add_subdirectory(engine/world_stream) # item 236
if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    add_subdirectory(engine/physics)
    add_subdirectory(engine/physics_interact)
    add_subdirectory(engine/audio)
    if(YR_ENABLE_AUDIO_GEN)
        add_subdirectory(engine/audio_gen) # item 215, off by default
    endif()
    add_subdirectory(engine/animation)
    add_subdirectory(engine/anim)       # Phase G3-a: ozz v0.17 AnimGraph & notifies
    add_subdirectory(engine/navigation) # item 196
    add_subdirectory(engine/ai)         # item 196
endif()

# Layer 3: World & Gameplay
add_subdirectory(engine/scene)
if(YR_ENABLE_UI AND YR_ENABLE_PHASE3_SUBSYSTEMS)
    add_subdirectory(engine/flow)  # item 235
endif()
if(YR_ENABLE_SCRIPT)
    add_subdirectory(engine/script)
endif()

# Layer 4: AI Bridge, Runtime & Apps
add_subdirectory(engine/ai_bridge)
add_subdirectory(engine/runtime)
if(YR_ENABLE_COMBAT)
    add_subdirectory(engine/combat) # Phase I-2: optional genre module (Layer 2), off by default
endif()
add_subdirectory(apps/yunreal_cli)
if(YR_ENABLE_EDITOR)
    add_subdirectory(engine/editor_overlay) # Phase G2-a
    add_subdirectory(apps/yunreal_editor)
    add_subdirectory(apps/yunreal_player)
endif()

if(YR_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# After every executable is defined: Slang runtime DLLs next to each (cmake/RuntimeDlls.cmake).
yr_deploy_slang_runtime()
yr_deploy_onnxruntime()
