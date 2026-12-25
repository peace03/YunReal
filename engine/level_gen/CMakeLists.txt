# Item 229 (Phase F3-A): modular room-door procedural level generator (ProceduralDungeon MIT pattern).
# Layer 2: depends on yr_core, yr_ecs and yr_asset (Phase H-d trim sheets); glaze PRIVATE.
file(GLOB_RECURSE YR_LEVEL_GEN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_level_gen STATIC ${YR_LEVEL_GEN_SOURCES})
add_library(yr::level_gen ALIAS yr_level_gen)

target_include_directories(yr_level_gen PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_level_gen
    PUBLIC
        yr::core
        yr::ecs
        yr::asset
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
