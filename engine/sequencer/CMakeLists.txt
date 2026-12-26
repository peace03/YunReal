# Item 239 (Phase G2-c): spatial trigger volumes and the track-based cutscene sequencer
# (yr_sequencer). Layer 2, pure logic: overlap set difference -> Enter / Stay / Exit events, and a
# pure function (sequence, time) -> state. ECS / audio / animation / MCP glue lives in yr_runtime.
file(GLOB_RECURSE YR_SEQUENCER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_sequencer STATIC ${YR_SEQUENCER_SOURCES})
add_library(yr::sequencer ALIAS yr_sequencer)

target_include_directories(yr_sequencer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_sequencer
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        yr::camera
        glaze::glaze
)
