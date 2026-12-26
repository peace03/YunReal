add_library(yr_render_skin STATIC
    src/skinned_mesh_renderer.cpp
    src/character_skinning.cpp
    src/character_skinning_soft.cpp
    src/character_skinning_face.cpp
    src/nedo_solver.cpp
    src/hair_strands.cpp
    src/hair_strands_setup.cpp
    src/hair_strands_fast.cpp
    src/skin_shading.cpp
    src/skin_shading_setup.cpp
    src/skin_shading_face.cpp
)
add_library(yr::render_skin ALIAS yr_render_skin)

target_link_libraries(yr_render_skin
    PUBLIC
        yr_render_headers
        yr::render_rdg
        yr::rhi
        yr::asset
        yr::ecs
        yr::core
        yr_compiler_options
)
