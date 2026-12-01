file(GLOB_RECURSE YR_PHYSICS_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_physics STATIC ${YR_PHYSICS_SOURCES})
add_library(yr::physics ALIAS yr_physics)

# Jolt headers are third-party: keep them out of /W4 /WX scope.
set_target_properties(Jolt PROPERTIES SYSTEM TRUE)

target_include_directories(yr_physics PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_physics
    PUBLIC
        yr::core
        yr::ecs
        yr_compiler_options
    PRIVATE
        Jolt
)
