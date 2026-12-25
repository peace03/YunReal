#pragma once

// Item 235 (Phase G1-b): Backend-agnostic frontend UI interface (IUIBackend).
// Decouples engine/flow, engine/runtime, and apps from any concrete UI library (e.g. RmlUi 6.3).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/rhi/rhi_types.hpp"
#include "yunreal/ui/localization.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ui {

/// High-level semantic UI navigation actions (driven by keyboard OR gamepad input contexts).
enum class UiNavAction : u8 {
    Up = 0,
    Down,
    Left,
    Right,
    Confirm,
    Cancel,
    TabNext,
    TabPrev,
    PagePrev,
    PageNext,
    Pause,
};

enum class UiKey : u8 {
    Unknown = 0,
    Up,
    Down,
    Left,
    Right,
    Enter,
    Space,
    Escape,
    Tab,
    Backspace,
    Delete,
    Home,
    End,
    F8,
    F12,
};

/// dp ratio of a frontend viewport: 1dp = 1px between 1280x720 and 1920x1080, so text and targets keep
/// their size there; larger screens scale from 1920x1080, smaller ones shrink from 1280x720.
[[nodiscard]] f32 reference_dp_ratio(u32 width, u32 height) noexcept;

struct UiBackendDesc {
    u32 width = 1280;
    u32 height = 720;
    f32 dp_ratio = 1.0f;
    std::string initial_locale = "ko";
    std::filesystem::path shader_root;
    std::filesystem::path font_path;         ///< empty = auto-locate system TTF (Korean/Latin/CJK)
    std::filesystem::path fallback_font_path;///< optional secondary fallback TTF
    bool enable_debugger = true;             ///< allows runtime toggling of visual debugger
    bool headless_no_gpu = false;            ///< skips GPU upload when no IRhiDevice is attached
};

struct UiOverflowItem {
    std::string document_id;
    std::string element_id;
    std::string tag_name;
    std::string text_preview;
    f32 client_width = 0.0f;
    f32 client_height = 0.0f;
    f32 scroll_width = 0.0f;
    f32 scroll_height = 0.0f;
    f32 overflow_x_px = 0.0f;
    f32 overflow_y_px = 0.0f;
    bool clipped_by_viewport = false;
};

struct UiOverflowReport {
    std::string locale;
    u32 viewport_width = 0;
    u32 viewport_height = 0;
    u32 checked_elements = 0;
    u32 overflow_count = 0;
    f32 tolerance_px = 1.5f;
    std::vector<UiOverflowItem> items;
    // Layout rules (ui-layout-spec): interactive targets and the 5% safe area.
    u32 target_count = 0;
    f32 min_target_px = 0.0f;     ///< smallest width or height of a focusable element (rule: >= 44)
    f32 min_target_gap_px = 0.0f; ///< smallest distance between two of them (rule: >= 8), 0 with fewer than 2
    std::vector<std::string> layout_violations; ///< "<document>#<element>: <rule>"
};

struct UiBackendStats {
    std::string backend_name;
    bool initialized = false;
    bool debugger_visible = false;
    u32 viewport_width = 0;
    u32 viewport_height = 0;
    u32 loaded_documents = 0;
    u32 visible_documents = 0;
    u32 draw_calls = 0;
    u32 vertices = 0;
    u32 indices = 0;
    u32 msdf_glyphs_cached = 0;
    u32 msdf_atlas_rebuilds = 0;
    u32 var_cycle_warnings = 0;
    u32 var_missing_warnings = 0;
    u32 active_transitions = 0;
    f64 last_update_ms = 0.0;
    f64 last_render_ms = 0.0;
};

/// Action callback emitted when a UI button / interactive control is activated.
using UiActionCallback = std::function<void(std::string_view action_id, std::string_view arg)>;

/// Abstract UI backend interface (RmlUi 6.3 implementation lives behind create_rmlui_backend()).
class IUIBackend {
public:
    virtual ~IUIBackend() = default;

    [[nodiscard]] virtual Result<void> initialize(const UiBackendDesc& desc) = 0;
    virtual void shutdown() = 0;
    [[nodiscard]] virtual bool is_initialized() const noexcept = 0;

    virtual void set_viewport(u32 width, u32 height, f32 dp_ratio = 1.0f) = 0;

    [[nodiscard]] virtual Result<void> load_document(std::string_view id,
                                                     std::string_view rml_or_path,
                                                     bool is_file = false) = 0;
    virtual void unload_document(std::string_view id) = 0;
    virtual void show_document(std::string_view id, bool visible) = 0;
    [[nodiscard]] virtual bool has_document(std::string_view id) const = 0;

    /// Theme custom properties (CSS `--name: value`, resolved via RmlUi 6.3 `var()`).
    virtual void set_theme_variable(std::string_view name, std::string_view value) = 0;
    [[nodiscard]] virtual std::string computed_property(std::string_view doc_id,
                                                        std::string_view element_id,
                                                        std::string_view property) const = 0;

    /// Element inspection & mutation.
    virtual void set_element_text(std::string_view doc_id,
                                  std::string_view element_id,
                                  std::string_view utf8) = 0;
    virtual void set_element_class(std::string_view doc_id,
                                   std::string_view element_id,
                                   std::string_view class_name,
                                   bool active) = 0;

    /// Reactive data-model binding (model namespace + variable name).
    virtual void bind_string(std::string_view model, std::string_view name, std::string value) = 0;
    virtual void bind_int(std::string_view model, std::string_view name, i32 value) = 0;
    virtual void bind_float(std::string_view model, std::string_view name, f32 value) = 0;
    virtual void bind_bool(std::string_view model, std::string_view name, bool value) = 0;
    virtual void bind_string_list(std::string_view model,
                                  std::string_view name,
                                  std::vector<std::string> values) = 0;
    virtual void commit_model(std::string_view model) = 0;

    virtual void set_action_callback(UiActionCallback callback) = 0;

    /// Localization.
    virtual void load_string_table(const StringTable& table) = 0;
    virtual void set_locale(std::string_view locale) = 0;
    [[nodiscard]] virtual std::string locale() const = 0;
    [[nodiscard]] virtual std::string translate(std::string_view key) const = 0;

    /// Keyboard, mouse, and gamepad spatial navigation.
    virtual bool process_nav(UiNavAction action) = 0;
    virtual bool process_key(UiKey key, bool down, u32 modifiers = 0) = 0;
    virtual bool process_text(std::string_view utf8) = 0;
    virtual bool process_mouse_move(f32 x, f32 y) = 0;
    virtual bool process_mouse_button(u32 button, bool down) = 0;
    virtual bool process_mouse_wheel(f32 delta_y) = 0;

    virtual bool focus_element(std::string_view doc_id, std::string_view element_id) = 0;
    [[nodiscard]] virtual std::string focused_element_id() const = 0;
    virtual bool activate_focused() = 0;

    /// Advances transitions, animations, data bindings, and layout.
    virtual void update(f32 dt) = 0;

    /// Composites UI over `target` (existing scene contents preserved).
    [[nodiscard]] virtual Result<void> render(rhi::IRhiDevice& device,
                                              rhi::TextureHandle target,
                                              rhi::Format format,
                                              u32 width,
                                              u32 height) = 0;

    /// Releases GPU resources associated with `device` (safe to call before device destruction).
    virtual void release_gpu_resources(rhi::IRhiDevice& device) = 0;

    /// Visual debugger toggle (RmlUi Debugger).
    virtual void set_debugger_visible(bool visible) = 0;
    [[nodiscard]] virtual bool is_debugger_visible() const noexcept = 0;

    /// Automated text/box overflow QA across visible elements.
    [[nodiscard]] virtual UiOverflowReport audit_layout_overflow(
        std::string_view doc_id = {},
        f32 tolerance_px = 1.5f) const = 0;

    [[nodiscard]] virtual UiBackendStats stats() const = 0;
};

/// Minimal headless mock/null UI backend for contract and flow tests without GPU or RmlUi.
[[nodiscard]] std::unique_ptr<IUIBackend> create_null_ui_backend();

} // namespace yr::ui
