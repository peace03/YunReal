# Item 213 (Phase E3): chunked SDF voxel volumes (yr_voxel, Layer 2). Procedural SDF over yr::noise,
# sphere edits, Transvoxel meshing (Eric Lengyel's MIT tables from the pinned CPM download), LOD leaf
# selection and worker-thread streaming. Rendering, colliders and ECS glue live in yr_runtime.
file(GLOB YR_VOXEL_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")

add_library(yr_voxel STATIC ${YR_VOXEL_SOURCES})
add_library(yr::voxel ALIAS yr_voxel)

target_include_directories(yr_voxel PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(yr_voxel
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        Transvoxel::tables
        meshoptimizer
)
