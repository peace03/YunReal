file(GLOB_RECURSE YR_PHYSICS_AUDIO_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_physics_audio_tests ${YR_PHYSICS_AUDIO_TEST_SOURCES})

target_link_libraries(yr_physics_audio_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::physics
        yr::physics_interact
        yr::audio
        yr::heap_tracking # G3-b: the mixer render path must not allocate
        Jolt # Item 195: SoftBody rope comparison (test_phase_c2_softbody.cpp)
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_physics_audio_tests)
