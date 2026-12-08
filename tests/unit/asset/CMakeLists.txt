add_executable(yr_asset_tests
    test_asset.cpp
    test_asset_importer.cpp
    test_asset_lod_dds.cpp
    test_asset_hdr.cpp
    test_asset_heightmap.cpp
    test_shader_cache.cpp
)

target_link_libraries(yr_asset_tests
    PRIVATE
        yr::core
        yr::asset
        glaze::glaze
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_asset_tests)
