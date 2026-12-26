#pragma once

#include <imgui.h>

namespace yr::editor {

class EditorApp;

/// Toolbar button with the split view choices: off / clay / wireframe, divider position, HTML export.
void draw_split_view_menu(EditorApp& app);

/// Geometry view over the left part of the viewport image and the draggable divider. Draws nothing
/// while the split view is off. `right_label` names the image already drawn in the rectangle.
void draw_split_view(EditorApp& app, ImVec2 rect_min, ImVec2 rect_size, const char* right_label);

} // namespace yr::editor
