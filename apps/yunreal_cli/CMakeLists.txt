add_executable(yunreal_cli
    src/cmd_asset_import.cpp
    src/cmd_compare.cpp
    src/cmd_pak.cpp
    src/cmd_polyhaven.cpp
    src/cmd_project.cpp
    src/cmd_project_links.cpp
    src/cmd_hlod.cpp
    src/cmd_texture.cpp
    src/cmd_trellis.cpp
    src/cmd_vt.cpp
    src/headless_renderer.cpp
    src/hlod_write.cpp
    src/hlod_baker.cpp
    src/main.cpp
)
if(MSVC)
    target_sources(yunreal_cli PRIVATE ${YR_UTF8_MANIFEST})
endif()

# `vt build` writes packs with the runtime-internal SVT pack writer.
target_include_directories(yunreal_cli PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../engine/runtime/src")

target_link_libraries(yunreal_cli
    PRIVATE
        yr::runtime
        yr::ai_bridge
        yr::ecs
        yr::asset
        yr::vfs
        yr::rhi
        yr::platform
        yr::core
        glaze::glaze
        meshoptimizer
        yr_compiler_options
)

# AI VFX P1 review sheet (`vfx-review`) needs the Phase 3 VFX module.
if(TARGET yr::render_vfx)
    target_sources(yunreal_cli PRIVATE src/gif_writer.cpp src/vfx_review_sheet.cpp)
    target_link_libraries(yunreal_cli PRIVATE yr::render_vfx)
    target_compile_definitions(yunreal_cli PRIVATE YR_HAS_VFX_REVIEW=1)
endif()

# Experiment E1 (`portrait-review`): the only engine tool that creates the portrait renderer.
if(TARGET yr::render_portrait)
    target_sources(yunreal_cli PRIVATE src/portrait_review.cpp)
    target_link_libraries(yunreal_cli PRIVATE yr::render_portrait)
    target_compile_definitions(yunreal_cli PRIVATE YR_HAS_PORTRAIT_REVIEW=1)
endif()
