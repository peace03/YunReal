add_executable(yr_editor_tests
    test_editor_stub.cpp
)

target_link_libraries(yr_editor_tests
    PRIVATE
        yr::runtime
        imgui::imgui
        imguizmo::imguizmo
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_editor_tests)
