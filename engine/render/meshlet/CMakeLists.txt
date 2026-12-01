file(GLOB_RECURSE YR_RENDER_MESHLET_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(yr_render_meshlet STATIC ${YR_RENDER_MESHLET_SOURCES})
add_library(yr::render_meshlet ALIAS yr_render_meshlet)

target_link_libraries(yr_render_meshlet
    PUBLIC
        yr_render_headers
        yr::render_rdg
        yr::render_pbr
        yr::asset
        yr::rhi
        yr::core
        yr_compiler_options
    PRIVATE
        meshoptimizer
)
