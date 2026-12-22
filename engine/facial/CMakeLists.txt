# Item 221 (Phase F2-a): facial animation core (yr_facial). Layer 2, depends only on yr_core:
# ARKit-52 channel table, sparse blendshape sets + LBS morph offsets, keyframe clips
# (*.yfacial.json), layered player, procedural ARKit shapes for a head mesh without blendshapes,
# and the phoneme -> viseme lipsync fallback. Runtime / MCP glue lives in yr_runtime.
file(GLOB_RECURSE YR_FACIAL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_facial STATIC ${YR_FACIAL_SOURCES})
add_library(yr::facial ALIAS yr_facial)

target_include_directories(yr_facial PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_facial
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        glaze::glaze
)
