# Windows: every test executable runs through yr_test_launcher, for Catch2 discovery and under
# ctest. ctest starts tests with the default error mode, so only a launcher can keep a DLL missing
# at load time (or a crash) from opening a modal system dialog that stalls the run; see
# support/test_launcher.cpp. catch_discover_tests reads CROSSCOMPILING_EMULATOR for both.
if(WIN32)
    add_executable(yr_test_launcher support/test_launcher.cpp)
    target_link_libraries(yr_test_launcher PRIVATE yr_compiler_options)
    set(CMAKE_CROSSCOMPILING_EMULATOR "$<TARGET_FILE:yr_test_launcher>")
endif()

# Every test executable below gets the CRT no-dialog shim and the no-user-shader-cache shim
# (see support/no_crash_dialogs.cpp, support/no_user_shader_cache.cpp).
add_library(yr_test_no_crash_dialogs OBJECT support/no_crash_dialogs.cpp support/no_user_shader_cache.cpp)
link_libraries(yr_test_no_crash_dialogs)
# Shared test helpers (support/test_temp.hpp: per-process temp paths) for every test below.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/support")

add_executable(yr_phase0_tests
    unit/test_phase0_contracts.cpp
)

target_link_libraries(yr_phase0_tests
    PRIVATE
        yr::core
        yr::platform
        yr::rhi
        yr::ecs
        yr::asset
        yr::ai_bridge
        Catch2::Catch2WithMain
        yr_compiler_options
)

if(DEFINED Catch2_SOURCE_DIR AND EXISTS "${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    include("${Catch2_SOURCE_DIR}/extras/Catch.cmake")
    catch_discover_tests(yr_phase0_tests)
else()
    include(Catch)
    catch_discover_tests(yr_phase0_tests)
endif()

add_subdirectory(unit/core_ecs)
add_subdirectory(unit/rhi)
add_subdirectory(unit/vfs)   # Phase G4-a: VFS .pak (Zstd 1.6.0 + GDeflate GPU)
if(WIN32)
    add_subdirectory(unit/crash)   # Phase G4-b
endif()
add_subdirectory(unit/asset)
add_subdirectory(unit/ai_bridge)
add_subdirectory(unit/rdg)
add_subdirectory(unit/pbr)
add_subdirectory(unit/postfx)
add_subdirectory(unit/voxel) # item 213
add_subdirectory(unit/coro_facial) # item 221
add_subdirectory(unit/inspector)   # item 229
add_subdirectory(unit/level_gen)   # item 229
add_subdirectory(unit/prefab)      # Phase G2-a
add_subdirectory(unit/world_stream) # item 236
add_subdirectory(unit/hot_reload)   # Phase G2-b
if(YR_ENABLE_UI)
    add_subdirectory(unit/ui)      # item 235
endif()
if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    if(YR_ENABLE_UI)
        add_subdirectory(unit/flow) # item 235
    endif()
    add_subdirectory(unit/meshlet)
    add_subdirectory(unit/rt_gi)
    add_subdirectory(unit/portrait) # experiment E1
    add_subdirectory(unit/physics_audio)
    add_subdirectory(unit/ai_nav) # item 196
    add_subdirectory(unit/anim_vfx)
    add_subdirectory(unit/anim)    # Phase G3-a: ozz v0.17 AnimGraph & notifies
    add_subdirectory(unit/forensics) # item 205
    add_subdirectory(unit/narrative) # item 208
    add_subdirectory(unit/camera) # Phase K
    add_subdirectory(unit/sequencer) # item 239
    if(TARGET yr::audio_gen)
        add_subdirectory(unit/audio_gen) # item 215, YR_ENABLE_AUDIO_GEN only
    endif()
endif()
if(YR_ENABLE_SCRIPT)
    add_subdirectory(unit/scene_script)
    add_subdirectory(integration)
endif()
add_subdirectory(unit/runtime)
if(TARGET yr::combat)
    add_subdirectory(unit/combat) # Phase I-2, YR_ENABLE_COMBAT only
endif()
if(YR_ENABLE_EDITOR)
    add_subdirectory(unit/editor)
    add_subdirectory(unit/editor_overlay) # Phase G2-a
endif()

# Experiment D M3: the TRELLIS bridge adapter against a loopback mock worker, with the real CLI.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND AND TARGET yunreal_cli)
    add_test(NAME trellis_bridge_client_mock_e2e
        COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/trellis_bridge" -v)
    set_tests_properties(trellis_bridge_client_mock_e2e PROPERTIES
        ENVIRONMENT "YUNREAL_CLI=$<TARGET_FILE:yunreal_cli>")
endif()

# Item 208: narrative soft-lock verifier (BFS always; the Z3 cases skip when z3-solver is missing).
if(Python3_Interpreter_FOUND)
    add_test(NAME narrative_verify_selftest
        COMMAND "${Python3_EXECUTABLE}" -B -m unittest discover -s "${PROJECT_SOURCE_DIR}/tools/narrative_verify" -v)
    # Item 211: every shipped CPM dependency needs a notice in THIRD_PARTY_LICENSES.md.
    add_test(NAME third_party_licenses_check
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/check_third_party_licenses.py"
            --root "${PROJECT_SOURCE_DIR}")
    add_test(NAME third_party_licenses_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/check_third_party_licenses.py" --self-test)
    # Item 222: model pack manifest (engine mirror, no weights in Git), setup CLI and brief -> slice planner.
    add_test(NAME packs_manifest_check
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/check_packs.py")
    add_test(NAME packs_manifest_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/check_packs.py" --self-test)
    add_test(NAME yunreal_setup_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/yunreal.py" setup --self-test)
    # Phase H-c2: pack:motion prompt-embedding cache (numpy only; no model, no GPU).
    add_test(NAME motion_embed_cache_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/packs/motion/tools/test_embed_cache.py")
    set_tests_properties(motion_embed_cache_selftest PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME contact_sheet_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/contact_sheet.py" --self-test)
    add_test(NAME brief_to_slice_selftest
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/brief_to_slice.py" --self-test)
    # Editor in-app update: update_engine.ps1 against a temporary local bare repository.
    if(WIN32)
        add_test(NAME update_engine_selftest
            COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/scripts/update_engine_selftest.py")
        set_tests_properties(update_engine_selftest PROPERTIES SKIP_RETURN_CODE 77)
    endif()
endif()

# Discovery runs each test executable through the launcher right after it links.
if(TARGET yr_test_launcher)
    yr_collect_executables("${CMAKE_CURRENT_SOURCE_DIR}" yr_test_executables)
    list(REMOVE_ITEM yr_test_executables yr_test_launcher)
    foreach(test_exe IN LISTS yr_test_executables)
        add_dependencies(${test_exe} yr_test_launcher)
    endforeach()
endif()
