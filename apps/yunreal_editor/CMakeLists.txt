add_executable(yunreal_editor
    src/main.cpp
)

target_link_libraries(yunreal_editor
    PRIVATE
        yr::runtime
        imgui::imgui
        imguizmo::imguizmo
        yr_compiler_options
)
