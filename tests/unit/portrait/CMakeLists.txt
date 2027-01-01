# Experiment E1: portrait renderer ported from "Nobody". Reference numbers come from the original demo.
add_executable(yr_portrait_tests test_portrait_optics.cpp test_portrait_mesh.cpp test_portrait_hair.cpp test_portrait_person.cpp test_portrait_gpu.cpp)

target_include_directories(yr_portrait_tests PRIVATE "${PROJECT_SOURCE_DIR}/engine/render/portrait/src")
target_compile_definitions(yr_portrait_tests PRIVATE YR_REPO_ROOT="${PROJECT_SOURCE_DIR}")
target_link_libraries(yr_portrait_tests
    PRIVATE
        yr::render_portrait
        yr::vfs
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_portrait_tests)
