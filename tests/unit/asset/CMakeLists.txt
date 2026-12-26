add_executable(yr_asset_tests
    test_asset.cpp
    test_asset_importer.cpp
    test_asset_import_process.cpp
    test_asset_lod_dds.cpp
    test_asset_cutout_mips.cpp
    test_asset_hdr.cpp
    test_asset_heightmap.cpp
    test_generated_asset.cpp
    test_mesh_lint.cpp
    test_mesh_quality.cpp
    test_mesh_shape_diff.cpp
    test_mesh_recipe.cpp
    test_shader_cache.cpp
    test_split_compare.cpp
    test_shader_permutations.cpp
    test_terrain_gen.cpp
    test_msdf_font.cpp
    test_asset_conditioner.cpp
    test_trim_sheet.cpp
    test_mesh_optimize.cpp
    test_material_graph.cpp
)

target_link_libraries(yr_asset_tests
    PRIVATE
        yr::core
        yr::asset
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

# Experiment D prop recipes are linted as part of the suite.
target_compile_definitions(yr_asset_tests PRIVATE
    YR_EXP_D_RECIPES_DIR="${PROJECT_SOURCE_DIR}/docs/experiments/exp_d_manifold_lint/recipes"
    YR_E4_EFFECTS_DIR="${PROJECT_SOURCE_DIR}/docs/experiments/phase_e4/effects"
    YR_TRIM_SHEETS_DIR="${PROJECT_SOURCE_DIR}/samples/trim_sheets")

target_include_directories(yr_asset_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")

catch_discover_tests(yr_asset_tests)
