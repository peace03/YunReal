add_library(yr_runtime STATIC
    src/engine_runtime.cpp
    src/runtime_ai.cpp
    src/runtime_anim_graph.cpp
    src/runtime_audio.cpp
    src/runtime_character.cpp
    src/runtime_character_correctives.cpp
    src/runtime_character_crowd.cpp
    src/runtime_character_face.cpp
    src/runtime_character_garment.cpp
    src/runtime_character_hair.cpp
    src/runtime_character_mcp.cpp
    src/runtime_character_skin.cpp
    src/runtime_forensics.cpp
    src/runtime_portrait.cpp
    src/runtime_forensics_debris.cpp
    src/runtime_forensics_mcp.cpp
    src/runtime_narrative.cpp
    src/runtime_narrative_camera.cpp
    src/runtime_camera_framing.cpp
    src/runtime_camera_rig.cpp
    src/runtime_camera_rig_mcp.cpp
    src/runtime_narrative_mcp.cpp
    src/runtime_camera_mcp.cpp
    src/runtime_character_soft.cpp
    src/runtime_coro.cpp
    src/runtime_facial.cpp
    src/runtime_audio_mcp.cpp
    src/runtime_facial_mcp.cpp
    src/runtime_level_gen.cpp
    src/runtime_inspector.cpp
    src/runtime_inspector_adapters.cpp
    src/runtime_prefab_edit.cpp
    src/runtime_flow_ui.cpp
    src/playtest_runner.cpp
    src/runtime_foliage.cpp
    src/runtime_grass.cpp
    src/runtime_grass_mcp.cpp
    src/runtime_lens.cpp
    src/runtime_fx.cpp
    src/runtime_fx_mcp.cpp
    src/runtime_style.cpp
    src/runtime_decal.cpp
    src/runtime_phase_e4.cpp
    src/runtime_frame.cpp
    src/runtime_hot_reload.cpp
    src/runtime_interact.cpp
    src/runtime_machines.cpp
    src/runtime_screens.cpp
    src/runtime_sequencer.cpp
    src/runtime_sequencer_apply.cpp
    src/runtime_sequencer_mcp.cpp
    src/runtime_triggers.cpp
    src/runtime_material.cpp
    src/runtime_mcp_bridge.cpp
    src/runtime_pak.cpp
    src/runtime_physics.cpp
    src/runtime_preload.cpp
    src/runtime_profile.cpp
    src/runtime_renderer.cpp
    src/runtime_scalability.cpp
    src/runtime_mesh_cache.cpp
    src/runtime_rt_lighting.cpp
    src/runtime_screenshot.cpp
    src/runtime_sightline.cpp
    src/runtime_spatial_query.cpp
    src/runtime_scene_delta.cpp
    src/runtime_sim.cpp
    src/runtime_streaming.cpp
    src/runtime_streaming_cells.cpp
    src/runtime_streaming_release.cpp
    src/runtime_terrain.cpp
    src/runtime_terrain_vt.cpp
    src/runtime_terrain_control.cpp
    src/runtime_voxel.cpp
    src/runtime_voxel_mcp.cpp
    src/runtime_warnings.cpp
    src/runtime_water.cpp
    src/runtime_water_ripple.cpp
    src/runtime_weather.cpp
    src/runtime_world_stream.cpp
    src/runtime_world_stream_load.cpp
    src/runtime_world_stream_mcp.cpp
    src/runtime_world_stream_swap.cpp
)
add_library(yr::runtime ALIAS yr_runtime)

target_include_directories(yr_runtime
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_runtime
    PUBLIC
        yr::core
        yr::platform
        yr::rhi
        yr::ecs
        yr::asset
        yr::vfs
        yr::render
        yr::forensics
        yr::camera
        yr::narrative
        yr::sequencer
        yr::voxel
        yr::scene
        yr::ai_bridge
        yr::coro
        yr::facial
        yr::inspector
        yr::level_gen
        yr::prefab
        yr::world_stream
        yr::hot_reload
        glaze::glaze
        yr_compiler_options
)

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_runtime
        PUBLIC
            yr::render_portrait
            yr::physics
            yr::physics_interact
            yr::ai
            yr::animation
            yr::anim
            yr::audio
    )
    target_compile_definitions(yr_runtime PUBLIC YR_RUNTIME_HAS_PHASE3=1)
    # Item 219: ImpactAudio clip "modal:<material>" -> yr_audio_gen modal synthesis (YR_ENABLE_AUDIO_GEN
    # only; without it the scheme is unknown and plays nothing new).
    if(TARGET yr::audio_gen)
        target_link_libraries(yr_runtime PRIVATE yr::audio_gen)
        target_compile_definitions(yr_runtime PRIVATE YR_RUNTIME_HAS_AUDIO_GEN=1)
    endif()
endif()

if(YR_ENABLE_SCRIPT)
    target_link_libraries(yr_runtime
        PUBLIC
            yr::script
    )
    target_compile_definitions(yr_runtime PUBLIC YR_RUNTIME_HAS_SCRIPT=1)
endif()

if(YR_ENABLE_UI AND YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_runtime
        PUBLIC
            yr::ui
            yr::flow
    )
    target_compile_definitions(yr_runtime PUBLIC YR_RUNTIME_HAS_FLOW_UI=1)
endif()

if(MSVC)
    # Glaze reflection of every scene component (item 196 added three) overflows the default COFF
    # section count of the MCP bridge in Debug (C1128), as with yr_ecs scene_codec.cpp.
    set_source_files_properties(src/runtime_mcp_bridge.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()
