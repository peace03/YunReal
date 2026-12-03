add_executable(yunreal_player
    src/main.cpp
    src/player_app.cpp
    src/player_aov_extras.cpp
    src/player_depth_aov.cpp
    src/player_hud.cpp
    src/player_input.cpp
    src/player_options.cpp
    src/swapchain_blit.cpp
)

target_link_libraries(yunreal_player
    PRIVATE
        yr::runtime
        yr::imgui_rhi
        yr_compiler_options
)
