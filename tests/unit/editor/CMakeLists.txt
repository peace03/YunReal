add_executable(yr_editor_tests
    test_editor_app.cpp
    test_emoji_tint.cpp
)

target_link_libraries(yr_editor_tests
    PRIVATE
        yr::editor_core
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_editor_tests)
