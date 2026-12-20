# Item 208 (Phase D1-d): narrative graph, hints, Ink export, camera director, telemetry.
file(GLOB_RECURSE YR_NARRATIVE_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_narrative_tests ${YR_NARRATIVE_TEST_SOURCES})

target_compile_definitions(yr_narrative_tests PRIVATE
    YR_NARRATIVE_SLICE="${PROJECT_SOURCE_DIR}/samples/skyline42/narrative/skyline42_hostage.yun.narrative.json"
    YR_NARRATIVE_SEED_CEX="${CMAKE_CURRENT_SOURCE_DIR}/data/seed_counterexamples.json")

target_link_libraries(yr_narrative_tests
    PRIVATE
        yr::narrative
        yr::core
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_narrative_tests)
