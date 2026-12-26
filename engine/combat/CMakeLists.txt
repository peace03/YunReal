# Phase I-2: optional combat / action / RPG genre module (Layer 2, YR_ENABLE_COMBAT, off by default).
# Depends only on yr_core and the camera math (+ glaze for the data tables). Nothing in the runtime, renderer or apps
# links it, so a build or a game that does not use it has no cost.
add_library(yr_combat STATIC
    src/geometry.cpp
    src/tables.cpp
    src/tables_compile.cpp
    src/world.cpp
    src/world_ability.cpp
    src/world_hit.cpp
    src/world_step.cpp
)
add_library(yr::combat ALIAS yr_combat)

target_include_directories(yr_combat PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_combat
    PUBLIC
        yr::core
        yr::camera
        yr_compiler_options
    PRIVATE
        glaze::glaze
)

# Demo scenario: simulates a fight, checks hit / i-frames / hitstop / knockback / abilities and
# renders captures through the unchanged runtime.
if(TARGET yr_runtime)
    add_executable(yr_combat_demo demo/combat_demo.cpp demo/demo_scene.cpp)
    target_link_libraries(yr_combat_demo PRIVATE yr::combat yr::runtime yr_compiler_options)
    target_compile_definitions(yr_combat_demo PRIVATE "YR_SAMPLES_DIR=\"${CMAKE_SOURCE_DIR}/samples\"")
endif()
