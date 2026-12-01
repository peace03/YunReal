file(GLOB_RECURSE YR_MESHLET_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_meshlet_tests ${YR_MESHLET_TEST_SOURCES})

target_link_libraries(yr_meshlet_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::render_rdg
        yr::render_pbr
        yr::asset
        yr::render_meshlet
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_meshlet_tests)
