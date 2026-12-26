// Item 235 (Phase G1-b): RmlUi 6.3 (MIT) backend implementing IUIBackend.
// Features: RCSS var()/fallback/cycle tracking, CSS transitions, reactive DataModel binding,
// keyboard + gamepad spatial navigation, multi-locale StringTable + automated overflow QA,
// custom MSDF font engine (zero FreeType), pure yr::rhi renderer, and RmlUi Visual Debugger.

#include "yunreal/ui/rmlui_backend.hpp"

#include "rmlui_font_adapter.hpp"
#include "rmlui_rhi_renderer.hpp"
#include "yunreal/core/log.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <RmlUi/Core.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Debugger.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::ui {

namespace {

// ---- Global RmlUi 6.3 process-level lifecycle (ref-counted across instances / tests) ----

class YrSystemInterface final : public Rml::SystemInterface {
public:
    f64 elapsed_s = 0.0;
    const StringTable* active_strings = nullptr;
    const std::string* active_locale = nullptr;
    u32 var_cycle_warnings = 0;
    u32 var_missing_warnings = 0;

    double GetElapsedTime() override { return elapsed_s; }

    int TranslateString(Rml::String& translated, const Rml::String& input) override {
        if (!active_strings || !active_locale) {
            translated = input;
            return 0;
        }
        // Translate tokens of the form `@key` inside RML text nodes.
        std::string out;
        out.reserve(input.size());
        int count = 0;
        usize pos = 0;
        while (pos < input.size()) {
            const usize at = input.find("{{@", pos);
            if (at == std::string::npos) {
                out.append(input.data() + pos, input.size() - pos);
                break;
            }
            const usize end = input.find("}}", at + 3);
            if (end == std::string::npos) {
                out.append(input.data() + pos, input.size() - pos);
                break;
            }
            out.append(input.data() + pos, at - pos);
            const std::string_view key(input.data() + at + 3, end - (at + 3));
            out += active_strings->translate(*active_locale, key);
            ++count;
            pos = end + 2;
        }
        translated = std::move(out);
        return count;
    }

    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override {
        if (message.find("cycle detected with variable") != Rml::String::npos) {
            ++var_cycle_warnings;
        } else if (message.find("not defined") != Rml::String::npos &&
                   message.find("variable") != Rml::String::npos) {
            ++var_missing_warnings;
        }
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) {
            yr::log_warn("[RmlUi] " + message);
        }
        return true;
    }
};

struct GlobalRmlState {
    std::mutex mutex;
    u32 ref_count = 0;
    std::atomic<u64> next_ctx_id{1};
    std::unique_ptr<YrSystemInterface> sys;
    std::unique_ptr<detail::RmlMsdfFontEngine> font;
    std::unique_ptr<detail::RmlUiRhiRenderer> renderer;
    Rml::Context* debugger_host = nullptr;
    bool debugger_initialized = false;
};

GlobalRmlState& global_rml() {
    static GlobalRmlState s;
    return s;
}

[[nodiscard]] Rml::Input::KeyIdentifier map_key(UiKey key) noexcept {
    using namespace Rml::Input;
    switch (key) {
        case UiKey::Up: return KI_UP;
        case UiKey::Down: return KI_DOWN;
        case UiKey::Left: return KI_LEFT;
        case UiKey::Right: return KI_RIGHT;
        case UiKey::Enter: return KI_RETURN;
        case UiKey::Space: return KI_SPACE;
        case UiKey::Escape: return KI_ESCAPE;
        case UiKey::Tab: return KI_TAB;
        case UiKey::Backspace: return KI_BACK;
        case UiKey::Delete: return KI_DELETE;
        case UiKey::Home: return KI_HOME;
        case UiKey::End: return KI_END;
        case UiKey::F8: return KI_F8;
        case UiKey::F12: return KI_F12;
        default: return KI_UNKNOWN;
    }
}

[[nodiscard]] bool is_element_visible(const Rml::Element* el) {
    if (!el) return false;
    const Rml::Element* cur = el;
    while (cur) {
        if (!cur->IsVisible(true)) return false;
        cur = cur->GetParentNode();
    }
    return true;
}

[[nodiscard]] bool is_focusable_element(const Rml::Element* el) {
    if (!el || !is_element_visible(el)) return false;
    if (el->HasAttribute("disabled")) return false;
    const std::string& tag = el->GetTagName();
    if (tag == "button" || tag == "input" || tag == "select") return true;
    if (el->HasAttribute("data-nav") || el->HasAttribute("data-action")) return true;
    if (const Rml::Variant* ti = el->GetAttribute("tabindex")) {
        return ti->Get<int>(-1) >= 0;
    }
    return false;
}

void collect_focusables(Rml::Element* el, std::vector<Rml::Element*>& out) {
    if (!el || !el->IsVisible(true)) return;
    if (is_focusable_element(el)) out.push_back(el);
    const int n = el->GetNumChildren();
    for (int i = 0; i < n; ++i) {
        collect_focusables(el->GetChild(i), out);
    }
}

struct BoxRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
    [[nodiscard]] f32 cx() const noexcept { return x + w * 0.5f; }
    [[nodiscard]] f32 cy() const noexcept { return y + h * 0.5f; }
};

[[nodiscard]] BoxRect element_screen_rect(Rml::Element* el) {
    const Rml::Vector2f pos = el->GetAbsoluteOffset(Rml::BoxArea::Border);
    const Rml::Vector2f sz = el->GetBox().GetSize(Rml::BoxArea::Border);
    return {pos.x, pos.y, sz.x, sz.y};
}

void collect_overflows(const std::string& doc_id,
                       Rml::Element* el,
                       u32 vp_w,
                       u32 vp_h,
                       f32 tol,
                       UiOverflowReport& report) {
    if (!el || !el->IsVisible(true)) return;
    const std::string& tag = el->GetTagName();
    if (tag != "body" && tag != "rml" && tag != "head" && tag != "style" && tag != "template") {
        const f32 cw = el->GetClientWidth();
        const f32 ch = el->GetClientHeight();
        const f32 sw = el->GetScrollWidth();
        const f32 sh = el->GetScrollHeight();
        const BoxRect rect = element_screen_rect(el);
        if (cw > 0.0f && ch > 0.0f) {
            ++report.checked_elements;
            const f32 ox = (std::max)(0.0f, sw - cw);
            const f32 oy = (std::max)(0.0f, sh - ch);
            const bool vp_clip = (rect.x < -tol) || (rect.y < -tol) ||
                                 (rect.x + rect.w > static_cast<f32>(vp_w) + tol) ||
                                 (rect.y + rect.h > static_cast<f32>(vp_h) + tol);
            // Ignore explicit scroll containers (overflow: auto/scroll) for scroll overflow, still check viewport clip.
            const bool allow_scroll = el->HasAttribute("data-scrollable");
            const bool has_scroll_ov = !allow_scroll && (ox > tol || oy > tol);
            if (has_scroll_ov || vp_clip) {
                ++report.overflow_count;
                std::string preview = el->GetInnerRML();
                if (preview.size() > 64u) preview.resize(64u);
                report.items.push_back({
                    .document_id = doc_id,
                    .element_id = el->GetId(),
                    .tag_name = tag,
                    .text_preview = std::move(preview),
                    .client_width = cw,
                    .client_height = ch,
                    .scroll_width = sw,
                    .scroll_height = sh,
                    .overflow_x_px = ox,
                    .overflow_y_px = oy,
                    .clipped_by_viewport = vp_clip,
                });
            }
        }
    }
    const int n = el->GetNumChildren();
    for (int i = 0; i < n; ++i) {
        collect_overflows(doc_id, el->GetChild(i), vp_w, vp_h, tol, report);
    }
}

[[nodiscard]] std::string element_label(const Rml::Element* el) {
    return el->GetId().empty() ? el->GetTagName() + "." + el->GetClassNames() : "#" + el->GetId();
}

/// Everything that paints a background or holds text must keep 5% of the screen free on each side.
/// Boxes that cover the whole viewport (backdrops) are meant to bleed.
void collect_unsafe(const std::string& doc_id, Rml::Element* el, f32 vp_w, f32 vp_h, UiOverflowReport& report) {
    if (!el->IsVisible(true)) return;
    const BoxRect r = element_screen_rect(el);
    const bool full_bleed = r.w >= vp_w - 1.0f && r.h >= vp_h - 1.0f;
    // What the player sees or presses: a painted box, a focusable element, or a box that holds text.
    bool matters = el->GetComputedValues().background_color().alpha > 0 ||
                   el->GetComputedValues().tab_index() == Rml::Style::TabIndex::Auto;
    for (int i = 0; i < el->GetNumChildren() && !matters; ++i) matters = el->GetChild(i)->GetTagName() == "#text";
    if (matters && !full_bleed && el->GetTagName() != "#text" && r.w > 0.0f && r.h > 0.0f) {
        const f32 mx = vp_w * 0.05f - 1.0f;
        const f32 my = vp_h * 0.05f - 1.0f;
        if (r.x < mx || r.y < my || r.x + r.w > vp_w - mx || r.y + r.h > vp_h - my) {
            report.layout_violations.push_back(doc_id + element_label(el) + ": outside the 5% safe area");
        }
    }
    for (int i = 0; i < el->GetNumChildren(); ++i) collect_unsafe(doc_id, el->GetChild(i), vp_w, vp_h, report);
}

void collect_targets(const std::string& doc_id, Rml::Element* doc, UiOverflowReport& report) {
    constexpr f32 kMinTarget = 44.0f - 0.5f;
    constexpr f32 kMinGap = 8.0f - 0.5f;
    std::vector<Rml::Element*> targets;
    f32 min_gap = (std::numeric_limits<f32>::max)();
    collect_focusables(doc, targets);
    for (usize i = 0; i < targets.size(); ++i) {
        const BoxRect a = element_screen_rect(targets[i]);
        const f32 side = (std::min)(a.w, a.h);
        report.min_target_px = report.target_count == 0u ? side : (std::min)(report.min_target_px, side);
        ++report.target_count;
        if (side < kMinTarget) {
            report.layout_violations.push_back(doc_id + element_label(targets[i]) + ": target " +
                                               std::to_string(std::lround(side)) + " px");
        }
        for (usize j = i + 1u; j < targets.size(); ++j) {
            const BoxRect b = element_screen_rect(targets[j]);
            const f32 dx = (std::max)({a.x - (b.x + b.w), b.x - (a.x + a.w), 0.0f});
            const f32 dy = (std::max)({a.y - (b.y + b.h), b.y - (a.y + a.h), 0.0f});
            const f32 gap = std::hypot(dx, dy);
            report.min_target_gap_px = (std::min)(min_gap, gap);
            min_gap = report.min_target_gap_px;
            if (gap < kMinGap) {
                report.layout_violations.push_back(doc_id + element_label(targets[i]) + " / " +
                                                   element_label(targets[j]) + ": gap " +
                                                   std::to_string(std::lround(gap)) + " px");
            }
        }
    }
}

/// `data-slider`: Left / Right step it ("<data-arg>:-1" / ":+1"), press and drag set it ("<data-arg>:=<0-1>").
[[nodiscard]] bool is_slider(const Rml::Element* el) { return el != nullptr && el->HasAttribute("data-slider"); }

class ActionClickListener final : public Rml::EventListener {
public:
    std::function<void(std::string_view, std::string_view)> on_trigger;

    void ProcessEvent(Rml::Event& event) override {
        if (!on_trigger) return;
        Rml::Element* target = event.GetCurrentElement();
        if (!target) target = event.GetTargetElement();
        if (!target) return;
        std::string action = target->GetAttribute<Rml::String>("data-action", "");
        if (action.empty()) action = target->GetId();
        std::string arg = target->GetAttribute<Rml::String>("data-arg", "");
        if (is_slider(target)) { // Phase K: press or drag puts the value under the pointer
            Rml::Element* track = target->QuerySelector(".slider-track");
            if (track == nullptr) return;
            const f32 x = event.GetParameter<float>("mouse_x", 0.0f);
            const f32 left = track->GetAbsoluteOffset(Rml::BoxArea::Content).x;
            const f32 width = (std::max)(track->GetBox().GetSize(Rml::BoxArea::Content).x, 1.0f);
            arg += ":=" + std::to_string(std::clamp((x - left) / width, 0.0f, 1.0f));
        }
        if (!action.empty()) {
            on_trigger(action, arg);
        }
    }
};

struct BoundModel {
    Rml::DataModelHandle handle;
    Rml::DataModelConstructor ctor;
    std::map<std::string, std::unique_ptr<Rml::String>> strings;
    std::map<std::string, std::unique_ptr<int>> ints;
    std::map<std::string, std::unique_ptr<float>> floats;
    std::map<std::string, std::unique_ptr<bool>> bools;
    std::map<std::string, std::unique_ptr<Rml::Vector<Rml::String>>> string_lists;
    bool array_registered = false;
};

struct LoadedDoc {
    std::string id;
    std::string raw_rml;
    bool is_file = false;
    bool visible = false;
    Rml::ElementDocument* doc = nullptr;
};

class RmlUiBackend final : public IUIBackend {
public:
    RmlUiBackend() = default;
    ~RmlUiBackend() override { shutdown(); }

    Result<void> initialize(const UiBackendDesc& desc) override {
        if (initialized_) shutdown();
        desc_ = desc;
        width_ = (std::max)(1u, desc.width);
        height_ = (std::max)(1u, desc.height);
        dp_ratio_ = (std::max)(0.25f, desc.dp_ratio);
        locale_ = desc.initial_locale.empty() ? "ko" : desc.initial_locale;
        strings_ = make_default_frontend_strings();

        auto& g = global_rml();
        std::scoped_lock lk(g.mutex);
        if (g.ref_count == 0) {
            g.sys = std::make_unique<YrSystemInterface>();
            g.font = std::make_unique<detail::RmlMsdfFontEngine>();
            g.font->configure_default_font(desc.font_path, desc.fallback_font_path);
            g.renderer = std::make_unique<detail::RmlUiRhiRenderer>(desc.shader_root);
            g.renderer->set_msdf_provider([](std::string_view uri) {
                return global_rml().font ? global_rml().font->atlas_for_uri(uri) : MsdfAtlasSnapshot{};
            });
            Rml::SetSystemInterface(g.sys.get());
            Rml::SetFontEngineInterface(g.font.get());
            Rml::SetRenderInterface(g.renderer.get());
            if (!Rml::Initialise()) {
                g.renderer.reset();
                g.font.reset();
                g.sys.reset();
                return make_error(ErrorCode::Unknown, "Rml::Initialise() failed.");
            }
        } else {
            if (!desc.shader_root.empty() && g.renderer) g.renderer->set_shader_root(desc.shader_root);
        }
        ++g.ref_count;

        ctx_name_ = "yr_ui_ctx_" + std::to_string(g.next_ctx_id.fetch_add(1));
        context_ = Rml::CreateContext(ctx_name_, Rml::Vector2i(static_cast<int>(width_), static_cast<int>(height_)));
        if (!context_) {
            --g.ref_count;
            if (g.ref_count == 0) {
                Rml::Shutdown();
                g.renderer.reset();
                g.font.reset();
                g.sys.reset();
            }
            return make_error(ErrorCode::Unknown, "Rml::CreateContext() failed.");
        }
        context_->SetDensityIndependentPixelRatio(dp_ratio_);

        if (desc.enable_debugger && !g.debugger_initialized) {
            if (Rml::Debugger::Initialise(context_)) {
                Rml::Debugger::SetVisible(false);
                g.debugger_initialized = true;
                g.debugger_host = context_;
            }
        }

        click_listener_ = std::make_unique<ActionClickListener>();
        click_listener_->on_trigger = [this](std::string_view action, std::string_view arg) {
            if (action_cb_) action_cb_(action, arg);
        };

        initialized_ = true;
        return {};
    }

    void shutdown() override {
        if (!initialized_) return;
        for (auto& [_, d] : docs_) {
            if (d.doc) {
                detach_listeners(d.doc);
                d.doc->Close();
                d.doc = nullptr;
            }
        }
        docs_.clear();
        doc_order_.clear();
        models_.clear();
        click_listener_.reset();

        auto& g = global_rml();
        std::scoped_lock lk(g.mutex);
        if (g.debugger_initialized && g.debugger_host == context_) {
            Rml::Debugger::Shutdown();
            g.debugger_initialized = false;
            g.debugger_host = nullptr;
        }
        if (context_) {
            Rml::RemoveContext(ctx_name_);
            context_ = nullptr;
        }
        if (g.ref_count > 0) {
            --g.ref_count;
            if (g.ref_count == 0) {
                if (g.debugger_initialized) {
                    Rml::Debugger::Shutdown();
                    g.debugger_initialized = false;
                    g.debugger_host = nullptr;
                }
                Rml::Shutdown();
                g.renderer.reset();
                g.font.reset();
                g.sys.reset();
            }
        }
        initialized_ = false;
    }

    bool is_initialized() const noexcept override { return initialized_; }

    void set_viewport(u32 width, u32 height, f32 dp_ratio) override {
        width_ = (std::max)(1u, width);
        height_ = (std::max)(1u, height);
        dp_ratio_ = (std::max)(0.25f, dp_ratio);
        if (context_) {
            context_->SetDimensions(Rml::Vector2i(static_cast<int>(width_), static_cast<int>(height_)));
            context_->SetDensityIndependentPixelRatio(dp_ratio_);
        }
    }

    Result<void> load_document(std::string_view id, std::string_view rml_or_path, bool is_file) override {
        if (!initialized_ || !context_) return make_error(ErrorCode::InvalidArgument, "UI backend not initialized.");
        const std::string key(id);
        unload_document(id);

        auto& g = global_rml();
        g.sys->active_strings = &strings_;
        g.sys->active_locale = &locale_;

        Rml::ElementDocument* doc = is_file
                                        ? context_->LoadDocument(Rml::String(rml_or_path))
                                        : context_->LoadDocumentFromMemory(Rml::String(rml_or_path), key + ".rml");
        if (!doc) {
            return make_error(ErrorCode::ParseError, "RmlUi failed to load document: " + key);
        }

        LoadedDoc ld;
        ld.id = key;
        ld.raw_rml = std::string(rml_or_path);
        ld.is_file = is_file;
        ld.visible = false;
        ld.doc = doc;
        apply_theme_vars_to_doc(doc);
        attach_listeners(doc);
        doc->Hide();
        docs_.emplace(key, std::move(ld));
        doc_order_.push_back(key);
        context_->Update();
        return {};
    }

    void unload_document(std::string_view id) override {
        const std::string key(id);
        auto it = docs_.find(key);
        if (it == docs_.end()) return;
        if (it->second.doc) {
            detach_listeners(it->second.doc);
            it->second.doc->Close();
            it->second.doc = nullptr;
        }
        docs_.erase(it);
        std::erase(doc_order_, key);
    }

    void show_document(std::string_view id, bool visible) override {
        auto it = docs_.find(std::string(id));
        if (it == docs_.end() || !it->second.doc) return;
        it->second.visible = visible;
        if (visible) {
            it->second.doc->Show();
            // Focus first focusable element automatically for controller/keyboard readiness.
            std::vector<Rml::Element*> focusables;
            collect_focusables(it->second.doc, focusables);
            if (!focusables.empty()) {
                focusables.front()->Focus();
            }
        } else {
            it->second.doc->Hide();
        }
        if (context_) context_->Update();
    }

    bool has_document(std::string_view id) const override {
        return docs_.contains(std::string(id));
    }

    void set_theme_variable(std::string_view name, std::string_view value) override {
        std::string prop(name);
        if (prop.rfind("--", 0) != 0) prop = "--" + prop;
        theme_vars_[prop] = std::string(value);
        for (auto& [_, d] : docs_) {
            if (d.doc) d.doc->SetProperty(prop, std::string(value));
        }
        if (context_) context_->Update();
    }

    std::string computed_property(std::string_view doc_id,
                                  std::string_view element_id,
                                  std::string_view property) const override {
        const auto it = docs_.find(std::string(doc_id));
        if (it == docs_.end() || !it->second.doc) return {};
        Rml::Element* el = element_id.empty() ? static_cast<Rml::Element*>(it->second.doc)
                                              : it->second.doc->GetElementById(Rml::String(element_id));
        if (!el) return {};
        if (const Rml::Property* p = el->GetProperty(Rml::String(property))) {
            return p->ToString();
        }
        return {};
    }

    void set_element_text(std::string_view doc_id, std::string_view element_id, std::string_view utf8) override {
        const auto it = docs_.find(std::string(doc_id));
        if (it == docs_.end() || !it->second.doc) return;
        if (Rml::Element* el = it->second.doc->GetElementById(Rml::String(element_id))) {
            el->SetInnerRML(Rml::String(utf8));
        }
    }

    void set_element_class(std::string_view doc_id, std::string_view element_id,
                           std::string_view class_name, bool active) override {
        const auto it = docs_.find(std::string(doc_id));
        if (it == docs_.end() || !it->second.doc) return;
        if (Rml::Element* el = it->second.doc->GetElementById(Rml::String(element_id))) {
            el->SetClass(Rml::String(class_name), active);
        }
    }

    void bind_string(std::string_view model, std::string_view name, std::string value) override {
        BoundModel* m = ensure_model(model);
        if (!m) return;
        const std::string key(name);
        auto& ptr = m->strings[key];
        const bool is_new = !ptr;
        if (is_new) ptr = std::make_unique<Rml::String>();
        *ptr = std::move(value);
        if (is_new) m->ctor.Bind(key, ptr.get());
        m->handle.DirtyVariable(key);
    }

    void bind_int(std::string_view model, std::string_view name, i32 value) override {
        BoundModel* m = ensure_model(model);
        if (!m) return;
        const std::string key(name);
        auto& ptr = m->ints[key];
        const bool is_new = !ptr;
        if (is_new) ptr = std::make_unique<int>(0);
        *ptr = static_cast<int>(value);
        if (is_new) m->ctor.Bind(key, ptr.get());
        m->handle.DirtyVariable(key);
    }

    void bind_float(std::string_view model, std::string_view name, f32 value) override {
        BoundModel* m = ensure_model(model);
        if (!m) return;
        const std::string key(name);
        auto& ptr = m->floats[key];
        const bool is_new = !ptr;
        if (is_new) ptr = std::make_unique<float>(0.0f);
        *ptr = value;
        if (is_new) m->ctor.Bind(key, ptr.get());
        m->handle.DirtyVariable(key);
    }

    void bind_bool(std::string_view model, std::string_view name, bool value) override {
        BoundModel* m = ensure_model(model);
        if (!m) return;
        const std::string key(name);
        auto& ptr = m->bools[key];
        const bool is_new = !ptr;
        if (is_new) ptr = std::make_unique<bool>(false);
        *ptr = value;
        if (is_new) m->ctor.Bind(key, ptr.get());
        m->handle.DirtyVariable(key);
    }

    void bind_string_list(std::string_view model, std::string_view name,
                          std::vector<std::string> values) override {
        BoundModel* m = ensure_model(model);
        if (!m) return;
        if (!m->array_registered) {
            m->ctor.RegisterArray<Rml::Vector<Rml::String>>();
            m->array_registered = true;
        }
        const std::string key(name);
        auto& ptr = m->string_lists[key];
        const bool is_new = !ptr;
        if (is_new) ptr = std::make_unique<Rml::Vector<Rml::String>>();
        ptr->assign(values.begin(), values.end());
        if (is_new) m->ctor.Bind(key, ptr.get());
        m->handle.DirtyVariable(key);
    }

    void commit_model(std::string_view model) override {
        if (auto it = models_.find(std::string(model)); it != models_.end()) {
            it->second->handle.DirtyAllVariables();
        }
        if (context_) context_->Update();
    }

    void set_action_callback(UiActionCallback callback) override { action_cb_ = std::move(callback); }

    void load_string_table(const StringTable& table) override {
        strings_ = table;
        reload_documents_for_locale();
    }

    void set_locale(std::string_view locale) override {
        if (locale.empty() || locale == locale_) return;
        locale_ = std::string(locale);
        reload_documents_for_locale();
    }

    std::string locale() const override { return locale_; }
    std::string translate(std::string_view key) const override { return strings_.translate(locale_, key); }

    bool process_nav(UiNavAction action) override {
        if (!initialized_ || !context_) return false;
        if (action == UiNavAction::Cancel) {
            if (action_cb_) action_cb_("__cancel", {});
            return true;
        }
        if (action == UiNavAction::Pause) {
            if (action_cb_) action_cb_("__pause", {});
            return true;
        }
        if (action == UiNavAction::Confirm) {
            return activate_focused();
        }

        Rml::ElementDocument* top = topmost_visible_doc();
        if (!top) return false;
        std::vector<Rml::Element*> focusables;
        collect_focusables(top, focusables);
        if (focusables.empty()) return false;

        Rml::Element* cur = context_->GetFocusElement();
        auto cur_it = std::ranges::find(focusables, cur);
        if (cur_it == focusables.end()) {
            focusables.front()->Focus();
            context_->Update();
            return true;
        }

        if (is_slider(cur) && (action == UiNavAction::Left || action == UiNavAction::Right)) {
            const std::string arg = cur->GetAttribute<Rml::String>("data-arg", "") + (action == UiNavAction::Right ? ":+1" : ":-1");
            if (action_cb_) action_cb_(cur->GetAttribute<Rml::String>("data-action", ""), arg);
            return true;
        }

        if (action == UiNavAction::TabNext || action == UiNavAction::PageNext) {
            const usize idx = (static_cast<usize>(cur_it - focusables.begin()) + 1u) % focusables.size();
            focusables[idx]->Focus();
            context_->Update();
            return true;
        }
        if (action == UiNavAction::TabPrev || action == UiNavAction::PagePrev) {
            const usize idx = (static_cast<usize>(cur_it - focusables.begin()) + focusables.size() - 1u) % focusables.size();
            focusables[idx]->Focus();
            context_->Update();
            return true;
        }

        // Spatial navigation: geometric cone scoring (primary axis distance + 2.5 * cross axis).
        const f32 dx_dir = (action == UiNavAction::Right) ? 1.0f : (action == UiNavAction::Left ? -1.0f : 0.0f);
        const f32 dy_dir = (action == UiNavAction::Down) ? 1.0f : (action == UiNavAction::Up ? -1.0f : 0.0f);
        const BoxRect from = element_screen_rect(*cur_it);

        Rml::Element* best = nullptr;
        f32 best_score = (std::numeric_limits<f32>::max)();
        for (Rml::Element* cand : focusables) {
            if (cand == *cur_it) continue;
            const BoxRect to = element_screen_rect(cand);
            const f32 vx = to.cx() - from.cx();
            const f32 vy = to.cy() - from.cy();
            const f32 primary = vx * dx_dir + vy * dy_dir;
            if (primary <= 1.0f) continue;
            const f32 perp = std::abs(vx * dy_dir - vy * dx_dir);
            const f32 score = primary + perp * 2.5f;
            if (score < best_score) {
                best_score = score;
                best = cand;
            }
        }
        if (!best) {
            // Wrap-around on vertical lists (Up from top -> bottom, Down from bottom -> top).
            const usize cur_idx = static_cast<usize>(cur_it - focusables.begin());
            if (action == UiNavAction::Down || action == UiNavAction::Right) {
                best = focusables[(cur_idx + 1u) % focusables.size()];
            } else if (action == UiNavAction::Up || action == UiNavAction::Left) {
                best = focusables[(cur_idx + focusables.size() - 1u) % focusables.size()];
            }
        }
        if (best) {
            best->Focus();
            context_->Update();
            return true;
        }
        return false;
    }

    bool process_key(UiKey key, bool down, u32 modifiers) override {
        if (!initialized_ || !context_) return false;
        if (down && key == UiKey::F8) {
            set_debugger_visible(!is_debugger_visible());
            return true;
        }
        const auto rk = map_key(key);
        if (rk == Rml::Input::KI_UNKNOWN) return false;
        return down ? !context_->ProcessKeyDown(rk, static_cast<int>(modifiers))
                    : !context_->ProcessKeyUp(rk, static_cast<int>(modifiers));
    }

    bool process_text(std::string_view utf8) override {
        if (!initialized_ || !context_) return false;
        return !context_->ProcessTextInput(Rml::String(utf8));
    }

    bool process_mouse_move(f32 x, f32 y) override {
        if (!initialized_ || !context_) return false;
        return !context_->ProcessMouseMove(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y)), 0);
    }

    bool process_mouse_button(u32 button, bool down) override {
        if (!initialized_ || !context_) return false;
        return down ? !context_->ProcessMouseButtonDown(static_cast<int>(button), 0)
                    : !context_->ProcessMouseButtonUp(static_cast<int>(button), 0);
    }

    bool process_mouse_wheel(f32 delta_y) override {
        if (!initialized_ || !context_) return false;
        return !context_->ProcessMouseWheel(-delta_y, 0);
    }

    bool focus_element(std::string_view doc_id, std::string_view element_id) override {
        const auto it = docs_.find(std::string(doc_id));
        if (it == docs_.end() || !it->second.doc) return false;
        if (Rml::Element* el = it->second.doc->GetElementById(Rml::String(element_id))) {
            el->Focus();
            if (context_) context_->Update();
            return true;
        }
        return false;
    }

    std::string focused_element_id() const override {
        if (!context_) return {};
        if (Rml::Element* el = context_->GetFocusElement()) return el->GetId();
        return {};
    }

    bool activate_focused() override {
        if (!context_) return false;
        Rml::Element* el = context_->GetFocusElement();
        if (!el) return false;
        if (is_slider(el)) return true; // nothing to confirm: Left / Right already changed it
        el->Click();
        context_->Update();
        return true;
    }

    void update(f32 dt) override {
        if (!initialized_ || !context_) return;
        const auto t0 = std::chrono::steady_clock::now();
        auto& g = global_rml();
        g.sys->elapsed_s += static_cast<f64>((std::max)(0.0f, dt));
        g.sys->active_strings = &strings_;
        g.sys->active_locale = &locale_;
        context_->Update();
        last_update_ms_ = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }

    Result<void> render(rhi::IRhiDevice& device,
                        rhi::TextureHandle target,
                        rhi::Format format,
                        u32 width,
                        u32 height) override {
        if (!initialized_ || !context_) return {};
        if (width != width_ || height != height_) set_viewport(width, height, dp_ratio_);
        const auto t0 = std::chrono::steady_clock::now();
        auto& g = global_rml();
        if (!g.renderer) return {};
        if (auto b = g.renderer->begin_frame(device, target, format, width_, height_); !b) return b;
        context_->Render();
        auto stats = g.renderer->end_frame(device);
        if (!stats) return std::unexpected(stats.error());
        last_draw_calls_ = stats->draw_calls;
        last_vertices_ = stats->vertices;
        last_indices_ = stats->indices;
        last_render_ms_ = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return {};
    }

    void release_gpu_resources(rhi::IRhiDevice& device) override {
        auto& g = global_rml();
        std::scoped_lock lk(g.mutex);
        if (g.renderer) g.renderer->destroy_gpu(device);
    }

    void set_debugger_visible(bool visible) override {
        auto& g = global_rml();
        if (g.debugger_initialized && context_) {
            Rml::Debugger::SetContext(context_);
            Rml::Debugger::SetVisible(visible);
        }
        debugger_visible_ = visible && g.debugger_initialized;
    }

    bool is_debugger_visible() const noexcept override { return debugger_visible_; }

    UiOverflowReport audit_layout_overflow(std::string_view doc_id, f32 tolerance_px) const override {
        UiOverflowReport report{
            .locale = locale_,
            .viewport_width = width_,
            .viewport_height = height_,
            .tolerance_px = tolerance_px,
        };
        if (!initialized_) return report;
        for (const auto& [id, d] : docs_) {
            if (!doc_id.empty() && id != doc_id) continue;
            if (!d.doc || !d.visible) continue;
            collect_overflows(id, d.doc, width_, height_, tolerance_px, report);
            collect_unsafe(id, d.doc, static_cast<f32>(width_), static_cast<f32>(height_), report);
            collect_targets(id, d.doc, report);
        }
        return report;
    }

    UiBackendStats stats() const override {
        u32 visible = 0;
        for (const auto& [_, d] : docs_) {
            if (d.visible) ++visible;
        }
        const auto& g = global_rml();
        return UiBackendStats{
            .backend_name = "rmlui-6.3-msdf",
            .initialized = initialized_,
            .debugger_visible = debugger_visible_,
            .viewport_width = width_,
            .viewport_height = height_,
            .loaded_documents = static_cast<u32>(docs_.size()),
            .visible_documents = visible,
            .draw_calls = last_draw_calls_,
            .vertices = last_vertices_,
            .indices = last_indices_,
            .msdf_glyphs_cached = g.font ? g.font->total_cached_glyphs() : 0u,
            .msdf_atlas_rebuilds = g.font ? g.font->total_atlas_rebuilds() : 0u,
            .var_cycle_warnings = g.sys ? g.sys->var_cycle_warnings : 0u,
            .var_missing_warnings = g.sys ? g.sys->var_missing_warnings : 0u,
            .active_transitions = 0,
            .last_update_ms = last_update_ms_,
            .last_render_ms = last_render_ms_,
        };
    }

private:
    BoundModel* ensure_model(std::string_view model) {
        if (!context_) return nullptr;
        const std::string key(model);
        if (auto it = models_.find(key); it != models_.end()) return it->second.get();
        Rml::DataModelConstructor ctor = context_->CreateDataModel(key);
        if (!ctor) return nullptr;
        auto bm = std::make_unique<BoundModel>();
        bm->ctor = ctor;
        bm->handle = ctor.GetModelHandle();
        BoundModel* raw = bm.get();
        models_.emplace(key, std::move(bm));
        return raw;
    }

    void apply_theme_vars_to_doc(Rml::ElementDocument* doc) {
        if (!doc) return;
        for (const auto& [k, v] : theme_vars_) {
            doc->SetProperty(k, v);
        }
    }

    void attach_listeners(Rml::Element* el) {
        if (!el || !click_listener_) return;
        if (is_slider(el)) {
            el->AddEventListener(Rml::EventId::Mousedown, click_listener_.get());
            el->AddEventListener(Rml::EventId::Drag, click_listener_.get());
        } else if (el->GetTagName() == "button" || el->HasAttribute("data-action")) {
            el->AddEventListener(Rml::EventId::Click, click_listener_.get());
        }
        const int n = el->GetNumChildren();
        for (int i = 0; i < n; ++i) attach_listeners(el->GetChild(i));
    }

    void detach_listeners(Rml::Element* el) {
        if (!el || !click_listener_) return;
        if (is_slider(el)) {
            el->RemoveEventListener(Rml::EventId::Mousedown, click_listener_.get());
            el->RemoveEventListener(Rml::EventId::Drag, click_listener_.get());
        } else if (el->GetTagName() == "button" || el->HasAttribute("data-action")) {
            el->RemoveEventListener(Rml::EventId::Click, click_listener_.get());
        }
        const int n = el->GetNumChildren();
        for (int i = 0; i < n; ++i) detach_listeners(el->GetChild(i));
    }

    Rml::ElementDocument* topmost_visible_doc() const {
        for (auto it = doc_order_.rbegin(); it != doc_order_.rend(); ++it) {
            if (const auto dit = docs_.find(*it); dit != docs_.end() && dit->second.visible && dit->second.doc) {
                return dit->second.doc;
            }
        }
        return nullptr;
    }

    void reload_documents_for_locale() {
        if (!initialized_ || !context_) return;
        const std::string focused = focused_element_id();
        auto& g = global_rml();
        // A subtitle or menu shown for the first time must not bake its glyphs in the frame.
        g.font->prebake(strings_.all_text(locale_));
        g.sys->active_strings = &strings_;
        g.sys->active_locale = &locale_;

        for (const std::string& id : doc_order_) {
            auto it = docs_.find(id);
            if (it == docs_.end()) continue;
            LoadedDoc& ld = it->second;
            const bool was_visible = ld.visible;
            if (ld.doc) {
                detach_listeners(ld.doc);
                ld.doc->Close();
                ld.doc = nullptr;
            }
            ld.doc = ld.is_file
                         ? context_->LoadDocument(ld.raw_rml)
                         : context_->LoadDocumentFromMemory(ld.raw_rml, ld.id + ".rml");
            if (ld.doc) {
                apply_theme_vars_to_doc(ld.doc);
                attach_listeners(ld.doc);
                if (was_visible) ld.doc->Show();
                else ld.doc->Hide();
            }
        }
        context_->Update();
        if (!focused.empty()) {
            if (Rml::ElementDocument* top = topmost_visible_doc()) {
                if (Rml::Element* el = top->GetElementById(focused)) el->Focus();
            }
        }
    }

    UiBackendDesc desc_{};
    bool initialized_ = false;
    bool debugger_visible_ = false;
    u32 width_ = 1280;
    u32 height_ = 720;
    f32 dp_ratio_ = 1.0f;
    std::string ctx_name_;
    Rml::Context* context_ = nullptr;
    std::string locale_ = "ko";
    StringTable strings_;
    UiActionCallback action_cb_;
    std::unique_ptr<ActionClickListener> click_listener_;
    std::map<std::string, std::string> theme_vars_;
    std::unordered_map<std::string, LoadedDoc> docs_;
    std::vector<std::string> doc_order_;
    std::unordered_map<std::string, std::unique_ptr<BoundModel>> models_;

    u32 last_draw_calls_ = 0;
    u32 last_vertices_ = 0;
    u32 last_indices_ = 0;
    f64 last_update_ms_ = 0.0;
    f64 last_render_ms_ = 0.0;
};

} // namespace

std::unique_ptr<IUIBackend> create_rmlui_backend() {
    return std::make_unique<RmlUiBackend>();
}

} // namespace yr::ui
