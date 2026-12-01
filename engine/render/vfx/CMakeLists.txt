file(GLOB_RECURSE YR_RENDER_VFX_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_render_vfx STATIC ${YR_RENDER_VFX_SOURCES})
add_library(yr::render_vfx ALIAS yr_render_vfx)

target_link_libraries(yr_render_vfx
    PUBLIC
        yr_render_headers
        yr::render_rdg
        yr::render_pbr
        yr::rhi
        yr::asset
        yr::core
        yr_compiler_options

)
