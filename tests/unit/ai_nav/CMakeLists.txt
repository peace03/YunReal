# Item 196 (Phase C3): navigation mesh, crowd avoidance, hearing bridge, director / stalker.
file(GLOB_RECURSE YR_AI_NAV_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_ai_nav_tests ${YR_AI_NAV_TEST_SOURCES})

target_link_libraries(yr_ai_nav_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::audio
        yr::navigation
        yr::ai
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_ai_nav_tests)
