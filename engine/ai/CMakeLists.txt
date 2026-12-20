# Item 196 (Phase C3): AI director + hearing / sight stalkers over the navigation mesh, and their ECS
# glue (AiWorld). Layer 2: depends on yr_core, yr_ecs, yr_audio (acoustic BVH hearing bridge) and
# yr_navigation.
file(GLOB_RECURSE YR_AI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_ai STATIC ${YR_AI_SOURCES})
add_library(yr::ai ALIAS yr_ai)

target_include_directories(yr_ai PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_ai
    PUBLIC
        yr::core
        yr::ecs
        yr::audio
        yr::navigation
        yr_compiler_options
)
