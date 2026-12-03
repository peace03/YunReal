add_executable(yr_runtime_tests
    test_runtime.cpp
    test_runtime_hdri.cpp
    test_runtime_instancing.cpp
    test_runtime_rt_gi.cpp
    test_runtime_emissive_glass.cpp
    test_runtime_physics.cpp
    test_runtime_highlight.cpp
    test_playtest_runner.cpp
    test_runtime_mcp_workflow.cpp
    test_runtime_terrain.cpp
)

target_link_libraries(yr_runtime_tests
    PRIVATE
        yr::runtime
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_runtime_tests)
