file(GLOB_RECURSE YR_RENDER_POSTFX_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(yr_render_postfx STATIC ${YR_RENDER_POSTFX_SOURCES})
add_library(yr::render_postfx ALIAS yr_render_postfx)

target_link_libraries(yr_render_postfx
    PUBLIC
        yr_render_headers
        yr::render_pbr
        yr::render_rdg
        yr::asset
        yr::ecs
        yr::rhi
        yr::core
        yr_compiler_options
)
