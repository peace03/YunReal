#pragma once

// Item 235 (Phase G1-b): Factory for the RmlUi 6.3 (MIT) + MSDF IUIBackend implementation.
// Keeps RmlUi headers completely private inside engine/ui.

#include "yunreal/ui/ui_backend.hpp"

#include <memory>

namespace yr::ui {

/// Creates the RmlUi 6.3 backend (MIT, RMLUI_FONT_ENGINE=none, custom MSDF font engine,
/// pure yr::rhi renderer, var()/fallback/cycle tracking, transitions, data binding,
/// controller spatial navigation, localization, overflow QA, visual debugger).
[[nodiscard]] std::unique_ptr<IUIBackend> create_rmlui_backend();

} // namespace yr::ui
