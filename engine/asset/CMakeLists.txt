add_library(yr_asset STATIC
    src/asset_stub.cpp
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
)
