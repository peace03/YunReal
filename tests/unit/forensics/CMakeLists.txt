# Item 205 (Phase D1-c): forensics module (pose cache, Voronoi pre-fracture, overlay builder, GPU passes).
file(GLOB_RECURSE YR_FORENSICS_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_forensics_tests ${YR_FORENSICS_TEST_SOURCES})

target_include_directories(yr_forensics_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/engine/forensics/src"
    "${PROJECT_SOURCE_DIR}/tests/support")

target_link_libraries(yr_forensics_tests
    PRIVATE
        yr::forensics
        yr::core
        yr::rhi
        yr::asset
        yr::render_rdg
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_forensics_tests)
