add_executable(yr_editor_tests
    test_editor_app.cpp
    test_engine_update.cpp
    test_split_view.cpp
    test_emoji_tint.cpp
    test_player_hud.cpp
    test_player_ui.cpp
    test_player_display.cpp
    # The player HUD overlay is compiled straight into the tests (the player is an executable).
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_hud.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_ui_font.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_ui_layout.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_ui_widgets.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_options.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/frame_pacer.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_loading.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/player_settings.cpp"
    "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src/swapchain_blit.cpp"
)

target_include_directories(yr_editor_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/apps/yunreal_player/src"
)

target_link_libraries(yr_editor_tests
    PRIVATE
        yr::editor_core
        Catch2::Catch2WithMain
        yr_compiler_options
)

catch_discover_tests(yr_editor_tests)
