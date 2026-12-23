# Phase G3-a: ozz-animation v0.17 AnimGraph, blend spaces, inertialization, bone masks,
# model-space two-bone & aim IK, root motion, iframe seek, and rising/falling edge notifies.
add_executable(yr_anim_tests
    test_anim_graph.cpp
    test_anim_runtime.cpp
)

target_link_libraries(yr_anim_tests
    PRIVATE
        yr::anim
        yr::animation
        yr::runtime
        yr::core
        yr::ecs
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

target_compile_definitions(yr_anim_tests PRIVATE
    YR_SAMPLES_DIR="${PROJECT_SOURCE_DIR}/samples"
    YR_ROOT_DIR="${PROJECT_SOURCE_DIR}"
)

catch_discover_tests(yr_anim_tests)
