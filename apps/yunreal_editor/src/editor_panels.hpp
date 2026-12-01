#pragma once

namespace yr::editor {

class EditorApp;

/// Draws the DockSpace and all 6 live-sync editor panels (Toolbar, 3D Viewport + ImGuizmo,
/// Scene Hierarchy, Component Inspector, GPU Profiler & Telemetry, and AI Bridge / MCP Console).
void draw_editor_ui(EditorApp& app);

} // namespace yr::editor
