add_library(yr_runtime STATIC
    src/engine_runtime.cpp
    src/runtime_audio.cpp
    src/playtest_runner.cpp
    src/runtime_foliage.cpp
    src/runtime_grass.cpp
    src/runtime_decal.cpp
    src/runtime_frame.cpp
    src/runtime_interact.cpp
    src/runtime_machines.cpp
    src/runtime_screens.cpp
    src/runtime_material.cpp
    src/runtime_mcp_bridge.cpp
    src/runtime_physics.cpp
    src/runtime_preload.cpp
    src/runtime_profile.cpp
    src/runtime_renderer.cpp
    src/runtime_rt_lighting.cpp
    src/runtime_screenshot.cpp
    src/runtime_sightline.cpp
    src/runtime_scene_delta.cpp
    src/runtime_sim.cpp
    src/runtime_streaming.cpp
    src/runtime_streaming_cells.cpp
    src/runtime_streaming_release.cpp
    src/runtime_terrain.cpp
    src/runtime_terrain_vt.cpp
    src/runtime_warnings.cpp
    src/runtime_water.cpp
    src/runtime_weather.cpp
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
        yr::render
        yr::scene
        yr::ai_bridge
        glaze::glaze
        yr_compiler_options
)

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_runtime
        PUBLIC
            yr::physics
            yr::physics_interact
            yr::animation
            yr::audio
    )
    target_compile_definitions(yr_runtime PUBLIC YR_RUNTIME_HAS_PHASE3=1)
endif()

if(YR_ENABLE_SCRIPT)
    target_link_libraries(yr_runtime
        PUBLIC
            yr::script
    )
    target_compile_definitions(yr_runtime PUBLIC YR_RUNTIME_HAS_SCRIPT=1)
endif()
