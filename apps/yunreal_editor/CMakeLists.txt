# Pure yr::rhi Dear ImGui renderer, shared by the editor and the player HUD.
add_library(yr_imgui_rhi STATIC
    src/imgui_rhi_renderer.cpp
    src/imgui_rhi_draw.cpp
)
add_library(yr::imgui_rhi ALIAS yr_imgui_rhi)

target_include_directories(yr_imgui_rhi
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_imgui_rhi
    PUBLIC
        yr::rhi
        imgui::imgui
    PRIVATE
        yr::asset
        yr_compiler_options
)

add_library(yr_editor_core STATIC
    src/editor_app.cpp
    src/editor_mcp_sync.cpp
    src/editor_panels.cpp
    src/editor_viewport.cpp
    src/editor_inspector.cpp
    src/editor_split_view.cpp
    src/editor_update_panel.cpp
    src/engine_update.cpp
)
if(MSVC)
    # Reflection over every scene component passes the default section limit of a debug object (Phase J-4).
    set_source_files_properties(src/editor_mcp_sync.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
endif()
add_library(yr::editor_core ALIAS yr_editor_core)

target_include_directories(yr_editor_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_editor_core
    PUBLIC
        yr::runtime
        yr::imgui_rhi
        yr::editor_overlay
        imgui::imgui
        imguizmo::imguizmo
        yr_compiler_options
)

add_executable(yunreal_editor
    src/main.cpp
)
if(MSVC)
    target_sources(yunreal_editor PRIVATE ${YR_UTF8_MANIFEST})
endif()

target_link_libraries(yunreal_editor
    PRIVATE
        yr::editor_core
        yr::heap_tracking
        yr_compiler_options
)
