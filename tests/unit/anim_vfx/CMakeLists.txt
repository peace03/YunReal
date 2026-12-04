file(GLOB_RECURSE YR_ANIM_VFX_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(yr_anim_vfx_tests
    ${YR_ANIM_VFX_TEST_SOURCES}
    # AI VFX P1: yunreal_cli `vfx-review` (GIF encoder + review sheet) compiled in for end-to-end tests.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src/gif_writer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src/vfx_review_sheet.cpp
)

target_include_directories(yr_anim_vfx_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src")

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
        yr::ai_bridge
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_anim_vfx_tests)
