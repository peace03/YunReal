# Phase I-2: yr_combat (YR_ENABLE_COMBAT only). Links yr::heap_tracking to prove step() never allocates.
add_executable(yr_combat_tests test_combat_sweep.cpp test_combat_gas.cpp test_combat_pipeline.cpp
    test_combat_camera.cpp)
target_link_libraries(yr_combat_tests
    PRIVATE
        yr::combat
        yr::core
        yr::heap_tracking
        Catch2::Catch2WithMain
        yr_compiler_options
)
target_compile_definitions(yr_combat_tests PRIVATE "YR_SAMPLES_DIR=\"${CMAKE_SOURCE_DIR}/samples\"")
catch_discover_tests(yr_combat_tests)
