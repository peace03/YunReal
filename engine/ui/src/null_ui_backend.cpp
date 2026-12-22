#include "yunreal/ui/ui_backend.hpp"

#include <map>
#include <string>
#include <unordered_map>

namespace yr::ui {

namespace {

class NullUiBackend final : public IUIBackend {
public:
    Result<void> initialize(const UiBackendDesc& desc) override {
        width_ = desc.width;
        height_ = desc.height;
        locale_ = desc.initial_locale;
        initialized_ = true;
        return {};
    }

    void shutdown() override {
        docs_.clear();
        vars_.clear();
        initialized_ = false;
    }

    bool is_initialized() const noexcept override { return initialized_; }

    void set_viewport(u32 width, u32 height, f32 /*dp_ratio*/) override {
        width_ = width;
        height_ = height;
    }

    Result<void> load_document(std::string_view id, std::string_view /*rml_or_path*/, bool /*is_file*/) override {
        docs_[std::string(id)] = DocState{.visible = false};
        return {};
    }

    void unload_document(std::string_view id) override { docs_.erase(std::string(id)); }

    void show_document(std::string_view id, bool visible) override {
        if (auto it = docs_.find(std::string(id)); it != docs_.end()) it->second.visible = visible;
    }

    bool has_document(std::string_view id) const override { return docs_.contains(std::string(id)); }

    void set_theme_variable(std::string_view name, std::string_view value) override {
        vars_[std::string(name)] = std::string(value);
    }

    std::string computed_property(std::string_view /*doc_id*/,
                                  std::string_view /*element_id*/,
                                  std::string_view property) const override {
        if (auto it = vars_.find(std::string(property)); it != vars_.end()) return it->second;
        return {};
    }

    void set_element_text(std::string_view /*doc_id*/, std::string_view /*element_id*/, std::string_view /*utf8*/) override {}
    void set_element_class(std::string_view /*doc_id*/, std::string_view /*element_id*/, std::string_view /*class_name*/, bool /*active*/) override {}

    void bind_string(std::string_view /*model*/, std::string_view /*name*/, std::string /*value*/) override {}
    void bind_int(std::string_view /*model*/, std::string_view /*name*/, i32 /*value*/) override {}
    void bind_float(std::string_view /*model*/, std::string_view /*name*/, f32 /*value*/) override {}
    void bind_bool(std::string_view /*model*/, std::string_view /*name*/, bool /*value*/) override {}
    void bind_string_list(std::string_view /*model*/, std::string_view /*name*/, std::vector<std::string> /*values*/) override {}
    void commit_model(std::string_view /*model*/) override {}

    void set_action_callback(UiActionCallback callback) override { action_cb_ = std::move(callback); }

    void load_string_table(const StringTable& table) override { strings_ = table; }
    void set_locale(std::string_view locale) override { locale_ = std::string(locale); }
    std::string locale() const override { return locale_; }
    std::string translate(std::string_view key) const override { return strings_.translate(locale_, key); }

    bool process_nav(UiNavAction action) override {
        if (action == UiNavAction::Confirm && action_cb_ && !focused_.empty()) {
            action_cb_(focused_, {});
            return true;
        }
        return false;
    }

    bool process_key(UiKey /*key*/, bool /*down*/, u32 /*modifiers*/) override { return false; }
    bool process_text(std::string_view /*utf8*/) override { return false; }
    bool process_mouse_move(f32 /*x*/, f32 /*y*/) override { return false; }
    bool process_mouse_button(u32 /*button*/, bool /*down*/) override { return false; }
    bool process_mouse_wheel(f32 /*delta_y*/) override { return false; }

    bool focus_element(std::string_view /*doc_id*/, std::string_view element_id) override {
        focused_ = std::string(element_id);
        return true;
    }

    std::string focused_element_id() const override { return focused_; }

    bool activate_focused() override {
        if (action_cb_ && !focused_.empty()) {
            action_cb_(focused_, {});
            return true;
        }
        return false;
    }

    void update(f32 /*dt*/) override {}

    Result<void> render(rhi::IRhiDevice& /*device*/,
                        rhi::TextureHandle /*target*/,
                        rhi::Format /*format*/,
                        u32 /*width*/,
                        u32 /*height*/) override {
        return {};
    }

    void release_gpu_resources(rhi::IRhiDevice& /*device*/) override {}

    void set_debugger_visible(bool visible) override { debugger_ = visible; }
    bool is_debugger_visible() const noexcept override { return debugger_; }

    UiOverflowReport audit_layout_overflow(std::string_view /*doc_id*/, f32 tolerance_px) const override {
        return UiOverflowReport{
            .locale = locale_,
            .viewport_width = width_,
            .viewport_height = height_,
            .checked_elements = 0,
            .overflow_count = 0,
            .tolerance_px = tolerance_px,
        };
    }

    UiBackendStats stats() const override {
        u32 visible = 0;
        for (const auto& [_, d] : docs_) {
            if (d.visible) ++visible;
        }
        return UiBackendStats{
            .backend_name = "null",
            .initialized = initialized_,
            .debugger_visible = debugger_,
            .viewport_width = width_,
            .viewport_height = height_,
            .loaded_documents = static_cast<u32>(docs_.size()),
            .visible_documents = visible,
        };
    }

private:
    struct DocState {
        bool visible = false;
    };

    bool initialized_ = false;
    bool debugger_ = false;
    u32 width_ = 1280;
    u32 height_ = 720;
    std::string locale_ = "ko";
    std::string focused_;
    StringTable strings_;
    UiActionCallback action_cb_;
    std::unordered_map<std::string, DocState> docs_;
    std::map<std::string, std::string> vars_;
};

} // namespace

std::unique_ptr<IUIBackend> create_null_ui_backend() {
    return std::make_unique<NullUiBackend>();
}

} // namespace yr::ui
