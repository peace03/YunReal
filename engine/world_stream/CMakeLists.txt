# Item 236 (Phase G1-c): level transitions — persistent world data, stable entity GUIDs, timeline
# based deferred GPU destruction and the transition state machine.
# Layer 2: depends only on yr_core and yr_rhi (glaze PRIVATE). ECS / asset glue lives in yr_runtime.
file(GLOB_RECURSE YR_WORLD_STREAM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_world_stream STATIC ${YR_WORLD_STREAM_SOURCES})
add_library(yr::world_stream ALIAS yr_world_stream)

target_include_directories(yr_world_stream PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_world_stream
    PUBLIC
        yr::core
        yr::rhi
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
