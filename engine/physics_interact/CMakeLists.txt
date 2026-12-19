# Item 194 (Phase C1): first-person tactile interaction (grab constraint, door / drawer / valve /
# cable plug / prop mechanisms, ECS glue). Layer 2: depends only on yr_physics, yr_ecs and yr_core.
file(GLOB_RECURSE YR_PHYSICS_INTERACT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_physics_interact STATIC ${YR_PHYSICS_INTERACT_SOURCES})
add_library(yr::physics_interact ALIAS yr_physics_interact)

target_include_directories(yr_physics_interact PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_physics_interact
    PUBLIC
        yr::core
        yr::ecs
        yr::physics
        yr_compiler_options
)
