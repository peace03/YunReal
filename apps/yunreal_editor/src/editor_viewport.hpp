#pragma once

namespace yr::editor {

class EditorApp;

/// Draws the 3D Viewport panel with AOV display, optional physics collider overlay, and ImGuizmo.
void draw_viewport_panel(EditorApp& app);

} // namespace yr::editor
