file(GLOB_RECURSE YR_SCENE_SCRIPT_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.hpp"
)

add_executable(yr_scene_script_tests ${YR_SCENE_SCRIPT_TEST_SOURCES})

target_link_libraries(yr_scene_script_tests
    PRIVATE
        yr::core
        yr::platform
        yr::ecs
        yr::scene
        yr::script
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_scene_script_tests)
