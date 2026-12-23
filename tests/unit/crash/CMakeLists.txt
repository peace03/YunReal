add_executable(yr_crash_tests test_crash.cpp)

target_link_libraries(yr_crash_tests
    PRIVATE
        yr::core
        yr::crash
        yr::rhi
        yr::asset
        Catch2::Catch2WithMain
        yr_compiler_options
)
add_dependencies(yr_crash_tests yr_crash_handler)

catch_discover_tests(yr_crash_tests)
