add_executable(yr_core_ecs_tests
    test_core_ecs.cpp
    test_atomic_write.cpp
    test_foliage_component.cpp
    test_terrain_component.cpp
    test_water_component.cpp
    test_postprocess_g08.cpp
    test_weather.cpp
    test_grass_biome_lens.cpp # Phase H-b
    test_surface_fx.cpp       # Phase I-4
    test_render_style.cpp
    test_fixed_step.cpp
    test_scene_delta.cpp
    test_noise.cpp
)

target_link_libraries(yr_core_ecs_tests
    PRIVATE
        yr::core
        yr::ecs
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_core_ecs_tests)
