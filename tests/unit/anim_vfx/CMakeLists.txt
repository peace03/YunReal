file(GLOB_RECURSE YR_ANIM_VFX_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_anim_vfx_tests ${YR_ANIM_VFX_TEST_SOURCES})

target_link_libraries(yr_anim_vfx_tests
    PRIVATE
        yr::core
        yr::ecs
        yr::rhi
        yr::animation
        yr::render_rdg
        yr::render_pbr
        yr::render_vfx
        yr::asset
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_anim_vfx_tests)
