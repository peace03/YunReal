add_library(yr_editor_core STATIC
    src/imgui_rhi_renderer.cpp
    src/imgui_rhi_draw.cpp
    src/editor_app.cpp
    src/editor_mcp_sync.cpp
    src/editor_panels.cpp
    src/editor_viewport.cpp
    src/editor_inspector.cpp
)
add_library(yr::editor_core ALIAS yr_editor_core)

target_include_directories(yr_editor_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_editor_core
    PUBLIC
        yr::runtime
        imgui::imgui
        imguizmo::imguizmo
        yr_compiler_options
)

add_executable(yunreal_editor
    src/main.cpp
)

target_link_libraries(yunreal_editor
    PRIVATE
        yr::editor_core
        yr_compiler_options
)
