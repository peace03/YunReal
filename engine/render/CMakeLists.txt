add_library(yr_render_headers INTERFACE)
target_include_directories(yr_render_headers
    INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

add_subdirectory(rdg)
add_subdirectory(pbr)
add_subdirectory(postfx)
add_subdirectory(skin)
if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    add_subdirectory(meshlet)
    add_subdirectory(rt_gi)
    add_subdirectory(vfx)
    add_subdirectory(portrait) # experiment E1, not part of yr::render
endif()

add_library(yr_render INTERFACE)
add_library(yr::render ALIAS yr_render)

target_link_libraries(yr_render
    INTERFACE
        yr::render_rdg
        yr::render_pbr
        yr::render_postfx
        yr::render_skin
)

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_render
        INTERFACE
            yr::render_meshlet
            yr::render_rt_gi
            yr::render_vfx
    )
endif()
