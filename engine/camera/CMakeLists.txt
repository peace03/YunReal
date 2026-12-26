# Phase K: camera director v2 core (yr_camera). Layer 2, pure math on yr_core only: frame-rate
# independent damping, quintic inertialization, trauma shake and other render-only post offsets,
# spline dolly, dead / soft zones, look-ahead and the physical lens. ECS / physics / MCP glue is in yr_runtime.
add_library(yr_camera STATIC
    src/damping.cpp
    src/dolly.cpp
    src/framing.cpp
    src/inertialization.cpp
    src/lens.cpp
    src/post_offset.cpp
)
add_library(yr::camera ALIAS yr_camera)

target_include_directories(yr_camera PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_camera PUBLIC yr::core yr_compiler_options)
