add_executable(yr_editor_tests
    test_editor_app.cpp
)

target_link_libraries(yr_editor_tests
    PRIVATE
        yr::editor_core
        Catch2::Catch2WithMain
        yr_compiler_options
)

# editor_math.hpp is an internal header of the editor app.
target_include_directories(yr_editor_tests PRIVATE "${PROJECT_SOURCE_DIR}/apps/yunreal_editor/src")

catch_discover_tests(yr_editor_tests)
