file(GLOB_RECURSE YR_RT_GI_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_rt_gi_tests ${YR_RT_GI_TEST_SOURCES})

target_link_libraries(yr_rt_gi_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::render_rdg
        yr::render_pbr
        yr::render_rt_gi
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_rt_gi_tests)
