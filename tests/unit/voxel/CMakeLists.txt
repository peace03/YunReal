# Item 213 (Phase E3): voxel SDF, Transvoxel seams across LODs, edits and streaming (CPU only).
file(GLOB_RECURSE YR_VOXEL_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_voxel_tests ${YR_VOXEL_TEST_SOURCES})

target_link_libraries(yr_voxel_tests
    PRIVATE
        yr::voxel
        yr::asset
        yr::core
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_voxel_tests)
