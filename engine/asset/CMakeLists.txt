add_library(yr_asset STATIC
    src/asset_importer.cpp
    src/asset_import_cards.cpp
    src/asset_import_process.cpp
    src/asset_import_material.cpp
    src/bc_encode.cpp
    src/dds.cpp
    src/generated_asset.cpp
    src/generated_asset_input.cpp
    src/generated_asset_mesh.cpp
    src/heightmap.cpp
    src/image_io.cpp
    src/mesh_loader.cpp
    src/mesh_glb_writer.cpp
    src/mesh_lint.cpp
    src/mesh_lint_geometry.cpp
    src/mesh_lint_options.cpp
    src/mesh_lod.cpp
    src/mesh_quality.cpp
    src/mesh_quality_uv.cpp
    src/mesh_recipe.cpp
    src/mesh_recipe_eval.cpp
    src/mesh_shape_diff.cpp
    src/mesh_shape_raster.cpp
    src/mesh_surface.cpp
    src/mesh_tangents.cpp
    src/scene_glb_writer.cpp
    src/shader_compiler.cpp
)
add_library(yr::asset ALIAS yr_asset)

target_include_directories(yr_asset
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_asset
    PUBLIC
        yr::core
        yr_compiler_options
    PRIVATE
        Vulkan::Slang
        fastgltf::fastgltf
        manifold
        glaze::glaze
        meshoptimizer
        stb::stb
)
