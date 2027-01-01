add_executable(yr_runtime_tests
    test_runtime.cpp
    test_runtime_audio.cpp
    test_runtime_hdri.cpp
    test_runtime_instancing.cpp
    test_runtime_rt_gi.cpp
    test_runtime_scalability.cpp
    test_runtime_emissive_glass.cpp
    test_runtime_forensics.cpp
    test_runtime_narrative.cpp
    test_runtime_physics.cpp
    test_runtime_highlight.cpp
    test_playtest_runner.cpp
    test_runtime_mcp_workflow.cpp
    test_runtime_foliage.cpp
    test_runtime_foliage_parts.cpp
    test_runtime_terrain.cpp
    test_runtime_terrain_vt.cpp
    test_runtime_terrain_control.cpp # item 213
    test_runtime_voxel.cpp           # item 213
    test_runtime_water.cpp
    test_runtime_water_ripple.cpp
    test_runtime_photo.cpp
    test_runtime_preload.cpp
    test_runtime_dynamic_sky.cpp
    test_runtime_material_cache.cpp
    test_runtime_streaming.cpp
    test_runtime_hlod_bake.cpp
    test_runtime_particles.cpp
    test_runtime_vfx.cpp
    test_runtime_vfx_flipbook.cpp
    test_runtime_vfx_halfres.cpp
    test_runtime_motion_blur_headless.cpp
    test_runtime_terrain_grounding.cpp
    test_runtime_capture_save.cpp
    test_runtime_look_preset.cpp
    test_runtime_detail_tricks.cpp
    test_runtime_material_textures.cpp
    test_runtime_material_alpha_uv.cpp
    test_runtime_sky_ibl_intensity.cpp
    test_runtime_time_of_day.cpp
    test_runtime_asset_mcp.cpp
    test_runtime_lod.cpp
    test_runtime_bc_textures.cpp
    test_runtime_normal_formats.cpp
    test_runtime_scene_path.cpp
    test_runtime_mesh_recipe.cpp
    test_runtime_generated_asset.cpp
    test_runtime_frame_pacing.cpp
    test_runtime_weather.cpp
    test_runtime_look_polish.cpp     # Phase H-b
    test_runtime_fx.cpp              # Phase I-4
    test_runtime_style.cpp
    test_runtime_interact.cpp
    test_runtime_character_mcp.cpp
    test_runtime_mesh_cache.cpp
    test_runtime_f3a.cpp
    test_runtime_world_stream.cpp    # item 236
    test_runtime_sequencer.cpp       # item 239
    test_runtime_hot_reload.cpp      # Phase G2-b
    test_runtime_camera.cpp          # Phase K
    test_runtime_spatial_query.cpp
    # ECR-G09 offline HLOD baker lives in yunreal_cli; compiled in to test bake -> runtime load.
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src/hlod_write.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src/hlod_baker.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src/cmd_vt.cpp
)

# SVT streamer tests drive the runtime-internal VtStreamer directly.
target_include_directories(yr_runtime_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../engine/runtime/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../apps/yunreal_cli/src"
    "${PROJECT_SOURCE_DIR}/tests/support")

target_compile_definitions(yr_runtime_tests PRIVATE
    YR_TRIM_SHEETS_DIR="${PROJECT_SOURCE_DIR}/samples/trim_sheets")
target_link_libraries(yr_runtime_tests
    PRIVATE
        yr::runtime
        yr::heap_tracking
        yr::asset
        yr::ecs
        glaze::glaze
        meshoptimizer
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_runtime_tests)
