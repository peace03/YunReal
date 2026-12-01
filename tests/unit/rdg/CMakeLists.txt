file(GLOB_RECURSE YR_RDG_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

add_executable(yr_rdg_tests ${YR_RDG_TEST_SOURCES})

target_link_libraries(yr_rdg_tests
    PRIVATE
        yr::core
        yr::rhi
        yr::render_rdg
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_rdg_tests)
