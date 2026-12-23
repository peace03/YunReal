# Phase G2-b: hot reload core (no GPU).
add_executable(yr_hot_reload_tests test_hot_reloader.cpp)
target_link_libraries(yr_hot_reload_tests PRIVATE yr::hot_reload Catch2::Catch2WithMain yr_compiler_options)
catch_discover_tests(yr_hot_reload_tests)
