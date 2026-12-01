file(GLOB_RECURSE YR_PBR_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

add_executable(yr_pbr_tests ${YR_PBR_TEST_SOURCES})

target_link_libraries(yr_pbr_tests
    PRIVATE
        yr::core
        yr::rhi
        yr::ecs
        yr::asset
        yr::render_rdg
        yr::render_pbr
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_pbr_tests)
