add_executable(yr_ai_bridge_tests
    test_ai_bridge.cpp
    test_anim_tools.cpp
    test_asset_tools.cpp
    test_audio_tools.cpp
    test_character_condition_tool.cpp
    test_generated_asset_tool.cpp
    test_look_qa_tools.cpp
    test_mesh_tools.cpp
    test_polyhaven_tools.cpp
    test_qa_dag_tools.cpp
    test_review_pack.cpp
    test_rig_tools.cpp
    test_scene_save_paths.cpp
    test_terrain_tools.cpp
    test_e1_tools.cpp
)

target_link_libraries(yr_ai_bridge_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::asset
        yr::scene
        yr::ai_bridge
        yr::animation
        Catch2::Catch2WithMain
        yr_compiler_options
)

# decode_base64's size limit is tested directly through the private header.
target_include_directories(yr_ai_bridge_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/engine/ai_bridge/src"
    "${PROJECT_SOURCE_DIR}/tests/support")

target_compile_definitions(yr_ai_bridge_tests PRIVATE YR_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/samples")

catch_discover_tests(yr_ai_bridge_tests)
