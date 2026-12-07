add_executable(yr_ai_bridge_tests
    test_ai_bridge.cpp
    test_asset_tools.cpp
    test_review_pack.cpp
    test_scene_save_paths.cpp
)

target_link_libraries(yr_ai_bridge_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::asset
        yr::ai_bridge
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_ai_bridge_tests)
