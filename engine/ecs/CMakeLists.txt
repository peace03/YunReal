add_library(yr_ecs STATIC
    src/world.cpp
    src/scene_codec.cpp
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
