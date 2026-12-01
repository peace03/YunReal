file(GLOB_RECURSE YR_RENDER_RT_GI_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_render_rt_gi STATIC ${YR_RENDER_RT_GI_SOURCES})
add_library(yr::render_rt_gi ALIAS yr_render_rt_gi)

target_link_libraries(yr_render_rt_gi
    PUBLIC
        yr_render_headers
        yr::render_rdg
        yr::render_pbr
        yr::asset
        yr::rhi
        yr::core
        yr_compiler_options

)
