add_library(yr_ai_bridge STATIC
    src/image_diff.cpp
    src/mcp_server.cpp
)
add_library(yr::ai_bridge ALIAS yr_ai_bridge)

target_include_directories(yr_ai_bridge
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_ai_bridge
    PUBLIC
        yr::core
        yr::ecs
        yr::rhi
        yr::asset
        glaze::glaze
        yr_compiler_options
)
