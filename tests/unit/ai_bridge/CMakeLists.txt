add_executable(yr_ai_bridge_tests
    test_ai_bridge.cpp
    test_asset_tools.cpp
    test_generated_asset_tool.cpp
    test_look_qa_tools.cpp
    test_mesh_tools.cpp
    test_qa_dag_tools.cpp
    test_review_pack.cpp
    test_scene_save_paths.cpp
)

target_link_libraries(yr_ai_bridge_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::asset
        yr::scene
        yr::ai_bridge
        Catch2::Catch2WithMain
        yr_compiler_options
)

# decode_base64's size limit is tested directly through the private header.
target_include_directories(yr_ai_bridge_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/engine/ai_bridge/src"
    "${PROJECT_SOURCE_DIR}/tests/support")

catch_discover_tests(yr_ai_bridge_tests)
