# Experiment E1: portrait renderer ported from "Nobody" (EddizEge/nobody, MIT). Off by default: only
# yunreal_cli `portrait-review` and its tests create one.
file(GLOB_RECURSE YR_RENDER_PORTRAIT_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_render_portrait STATIC ${YR_RENDER_PORTRAIT_SOURCES})
add_library(yr::render_portrait ALIAS yr_render_portrait)

target_link_libraries(yr_render_portrait
    PUBLIC
        yr_render_headers
        yr::rhi
        yr::asset
        yr::core
        yr_compiler_options
    PRIVATE
        yr::vfs
        glaze::glaze
)
