add_executable(yunreal_cli
    src/cmd_asset_import.cpp
    src/cmd_project.cpp
    src/headless_renderer.cpp
    src/main.cpp
)

target_link_libraries(yunreal_cli
    PRIVATE
        yr::ai_bridge
        yr::ecs
        yr::asset
        yr::rhi
        yr::platform
        yr::core
        yr_compiler_options
)
