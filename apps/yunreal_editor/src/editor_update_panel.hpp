#pragma once

#include "yunreal/core/types.hpp"

namespace yr::editor {

class EditorApp;

/// Update banner across the top of the editor with its dialogs. Returns the height it takes, 0 when hidden.
[[nodiscard]] f32 draw_update_banner(EditorApp& app);

/// "엔진" button of the toolbar: a menu with "업데이트 확인".
void draw_engine_menu(EditorApp& app);

} // namespace yr::editor
