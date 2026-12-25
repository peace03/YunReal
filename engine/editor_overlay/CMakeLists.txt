add_library(yr_editor_overlay STATIC
    src/debug_line_batcher.cpp
    src/debug_line_renderer.cpp
    src/gizmo_controller.cpp
    src/overlay_imgui_rhi.cpp
    src/overlay_layout.cpp
    src/overlay_look_panels.cpp
    src/overlay_panels.cpp
    src/editor_overlay.cpp
    src/tool_style.cpp
)
add_library(yr::editor_overlay ALIAS yr_editor_overlay)

target_include_directories(yr_editor_overlay
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(yr_editor_overlay
    PUBLIC
        yr::core
        yr::ecs
        yr::rhi
        yr::platform
        yr::inspector
        yr::prefab
        imgui::imgui
        imguizmo_quat::imguizmo_quat
    PRIVATE
        yr::asset
        glaze::glaze
        yr_compiler_options
)

if(YR_ENABLE_PHASE3_SUBSYSTEMS)
    target_link_libraries(yr_editor_overlay
        PUBLIC
            yr::physics
            yr::navigation
    )
    target_compile_definitions(yr_editor_overlay PUBLIC YR_OVERLAY_HAS_PHASE3=1)
endif()
