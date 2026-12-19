add_executable(yr_rhi_tests
    test_rhi.cpp
    test_rhi_epoch.cpp
)

target_link_libraries(yr_rhi_tests
    PRIVATE
        yr::core
        yr::platform
        yr::rhi
        yr::asset
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_rhi_tests)
