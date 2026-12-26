# Item 208 (Phase D1-d): camera graph, hints, Ink export, camera director, telemetry.
file(GLOB_RECURSE YR_NARRATIVE_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_camera_tests ${YR_NARRATIVE_TEST_SOURCES})

target_compile_definitions(yr_camera_tests PRIVATE
    YR_NARRATIVE_SLICE="${PROJECT_SOURCE_DIR}/samples/skyline42/camera/skyline42_hostage.yun.camera.json"
    YR_NARRATIVE_SEED_CEX="${CMAKE_CURRENT_SOURCE_DIR}/data/seed_counterexamples.json")

target_link_libraries(yr_camera_tests
    PRIVATE
        yr::camera
        yr::core
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_camera_tests)
