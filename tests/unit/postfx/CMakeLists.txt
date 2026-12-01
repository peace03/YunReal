file(GLOB_RECURSE YR_POSTFX_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

add_executable(yr_postfx_tests ${YR_POSTFX_TEST_SOURCES})

target_link_libraries(yr_postfx_tests
    PRIVATE
        yr::core
        yr::rhi
        yr::ecs
        yr::asset
        yr::render_rdg
        yr::render_pbr
        yr::render_postfx
        yr::ai_bridge
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_postfx_tests)
