file(GLOB_RECURSE YR_RENDER_RDG_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.hpp"
)

add_library(yr_render_rdg STATIC ${YR_RENDER_RDG_SOURCES})
add_library(yr::render_rdg ALIAS yr_render_rdg)

target_link_libraries(yr_render_rdg
    PUBLIC
        yr_render_headers
        yr::core
        yr::rhi
        glaze::glaze
        yr_compiler_options
)
