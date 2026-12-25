add_library(yr_ecs STATIC
    src/world.cpp
    src/scene_codec.cpp
    src/scene_delta.cpp
    src/weather.cpp
    src/grass_biome.cpp
    src/lens_droplets.cpp
    src/surface_fx.cpp
    src/render_style.cpp
)
add_library(yr::ecs ALIAS yr_ecs)

target_include_directories(yr_ecs
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_ecs
    PUBLIC
        yr::core
        flecs::flecs_static
        glaze::glaze
        yr_compiler_options
)

if(MSVC)
    # Glaze reflection of every scene component overflows the default COFF section count (Debug, C1128).
    set_source_files_properties(src/scene_codec.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()
