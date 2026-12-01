#pragma once

namespace yr::editor {

class EditorApp;

/// Draws the Component Inspector panel for the active selected entity with live MCP sync.
void draw_component_inspector_panel(EditorApp& app);

} // namespace yr::editor
