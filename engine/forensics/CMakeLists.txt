# Item 205 (Phase D1-c): forensics (yr_forensics). Layer 2: scan outline / analysis overlay /
# hologram GPU passes over the render graph, keyframe pose cache of the timeline scrubber and
# Voronoi pre-fracture (manifold, Apache-2.0, PRIVATE). ECS / physics glue lives in yr_runtime.
file(GLOB_RECURSE YR_FORENSICS_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_forensics STATIC ${YR_FORENSICS_SOURCES})
add_library(yr::forensics ALIAS yr_forensics)

target_include_directories(yr_forensics PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_forensics
    PUBLIC
        yr::core
        yr::rhi
        yr::asset
        yr::ecs
        yr_render_headers
        yr::render_rdg
        yr_compiler_options
    PRIVATE
        manifold
)
