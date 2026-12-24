// Phase H-b overlay panels: "Biome Grass" (preset buttons + shape / colour sliders of the terrain's
// GrassField) and "Lens Droplets" (PostProcessVolume lens fields + camera.splash buttons). Both start
// closed. Every edit is one undoable command; a slider drag merges into a single step.
#include "yunreal/editor_overlay/overlay_panel.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/grass_biome.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <glaze/glaze.hpp>
#include <string>
#include <vector>

namespace yr::editor_overlay {

namespace {

// Layout tokens (4 px base, 8 px rhythm; dense tool panel).
constexpr f32 kGap = 8.0f;            ///< between related controls
constexpr f32 kPanelPadding = 12.0f;  ///< inside the window
constexpr f32 kControlHeight = 24.0f; ///< sliders and buttons
constexpr f32 kLabelColumn = 128.0f;  ///< fixed label column, controls fill the rest
constexpr f32 kPanelWidth = 360.0f;
constexpr f32 kTop = 56.0f;           ///< below the (up to two-row) top bar
constexpr f32 kDefaultRight = 374.0f; ///< column of the default right panels plus margins
constexpr f32 kDefaultLeft = 360.0f;  ///< column of the default left panels plus margins

struct ScopedPanelStyle {
    ScopedPanelStyle() {
        const f32 pad_y = (std::max)(0.0f, (kControlHeight - ImGui::GetFontSize()) * 0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kPanelPadding, kPanelPadding));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(kGap, pad_y));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(kGap, 4.0f));
    }
    ~ScopedPanelStyle() { ImGui::PopStyleVar(3); }
    ScopedPanelStyle(const ScopedPanelStyle&) = delete;
    ScopedPanelStyle& operator=(const ScopedPanelStyle&) = delete;
};

/// Opens a panel in the free space between the default left and right panels. `slot` 0 and 1 sit side
/// by side; on a narrow viewport they share one column, top and bottom. Content scrolls.
[[nodiscard]] bool begin_panel(const char* title, bool* open, const OverlayFrameContext& ctx, f32 height, int slot) {
    const f32 w = static_cast<f32>(ctx.viewport_width);
    const f32 h = static_cast<f32>(ctx.viewport_height);
    const f32 pw = (std::min)(kPanelWidth, w - 2.0f * kPanelPadding);
    const f32 room = h - kTop - kPanelPadding;
    f32 x = (std::max)(kPanelPadding, w - kDefaultRight - pw);
    f32 y = kTop;
    f32 ph = (std::min)(height, room);
    if (x - pw - kGap >= kDefaultLeft) {
        x -= static_cast<f32>(slot) * (pw + kGap);
    } else {
        const f32 top = std::floor(room * 0.6f);
        ph = (std::min)(height, slot == 0 ? top : room - top - kGap);
        y += slot == 0 ? 0.0f : top + kGap;
    }
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(pw, ph), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2((std::min)(pw, 320.0f), 160.0f), ImVec2(w, h));
    return ImGui::Begin(title, open);
}

void section(const char* text) {
    ImGui::Dummy(ImVec2(0.0f, 4.0f));
    ImGui::SeparatorText(text);
}

/// Label in the fixed column; the control that follows fills the row.
void label(const char* text, const char* tip) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    if (tip != nullptr && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    ImGui::SameLine(kPanelPadding + kLabelColumn);
    ImGui::SetNextItemWidth(-1.0f);
}

[[nodiscard]] bool button_row(const char* text, int columns) {
    const f32 avail = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - kPanelPadding;
    const f32 n = static_cast<f32>(columns);
    return ImGui::Button(text, ImVec2((avail - kGap * (n - 1.0f)) / n, kControlHeight));
}

template <class T>
[[nodiscard]] std::string to_json(const T& v) {
    std::string out;
    (void)glz::write_json(v, out);
    return out;
}

/// Applies `next` to the entity and records the change of `path` as one (mergeable) undo step.
template <class C, class V>
void commit(OverlayFrameContext& ctx, flecs::entity e, const C& next, const std::string& path, const V& before,
            const V& after, const std::string& what) {
    e.set<C>(next);
    if (ctx.commands == nullptr) return;
    const std::string id = e.name().c_str();
    prefab::EditCommand cmd{};
    cmd.label = what + " " + id;
    cmd.source = "human";
    cmd.timestamp_ms = ctx.timestamp_ms;
    cmd.merge_key = "ui:" + path + ":" + id;
    cmd.ops.push_back(prefab::EditOp{.kind = "set_property",
                                     .target_id = id,
                                     .property_path = path,
                                     .before_json = to_json(before),
                                     .after_json = to_json(after)});
    if (auto r = ctx.commands->record_applied(std::move(cmd), true); !r && ctx.status_message != nullptr) {
        *ctx.status_message = r.error().message;
    }
}

template <class C>
struct SliderRow {
    const char* text;
    const char* key;
    f32 C::*member;
    f32 lo;
    f32 hi;
    const char* format;
    const char* tip;
};

template <class C>
void slider(OverlayFrameContext& ctx, flecs::entity e, const char* component, const SliderRow<C>& row) {
    C next = e.get<C>();
    const f32 before = next.*row.member;
    ImGui::PushID(row.key);
    label(row.text, row.tip);
    if (ImGui::SliderFloat("##v", &(next.*row.member), row.lo, row.hi, row.format, ImGuiSliderFlags_AlwaysClamp)) {
        commit(ctx, e, next, std::string("/") + component + "/" + row.key, before, next.*row.member, row.text);
    }
    ImGui::PopID();
}

using Grass = ecs::GrassField;
using Volume = ecs::PostProcessVolume;

class GrassBiomePanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "grass_biome"; }
    std::string_view title() const noexcept override { return "Biome Grass"; }
    std::string_view category() const noexcept override { return "World"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_) return;
        const ScopedPanelStyle style;
        if (begin_panel("Biome Grass", &visible_, ctx, 720.0f, 0)) draw_body(ctx);
        ImGui::End();
    }

private:
    void draw_body(OverlayFrameContext& ctx) {
        flecs::entity e{};
        if (ctx.world != nullptr) {
            // The renderer draws the first Terrain.
            ctx.world->raw().each([&](flecs::entity t, const ecs::Terrain&) {
                if (!e.is_valid()) e = t;
            });
        }
        if (!e.is_valid()) {
            ImGui::TextWrapped("This scene has no Terrain, so there is no grass to edit.");
            return;
        }
        if (!e.has<Grass>()) {
            ImGui::TextWrapped("The terrain has no grass yet.");
            if (button_row("Add grass", 1)) e.set<Grass>({});
            return;
        }
        if (!loaded_) {
            biomes_ = ecs::list_grass_biomes(ecs::grass_biome_dir());
            loaded_ = true;
        }
        ImGui::SeparatorText("Biome preset");
        if (biomes_.empty()) ImGui::TextWrapped("No presets found in samples/grass/biomes.");
        for (usize i = 0; i < biomes_.size(); ++i) {
            const ecs::GrassBiome& b = biomes_[i];
            if (i % 2u == 1u) ImGui::SameLine();
            if (button_row(b.name.c_str(), 2)) {
                const Grass before = e.get<Grass>();
                Grass next = before;
                if (auto r = ecs::apply_grass_params(next, b.params_json); r) {
                    commit(ctx, e, next, "/GrassField", before, next, "Biome " + b.name);
                } else if (ctx.status_message != nullptr) {
                    *ctx.status_message = r.error().message;
                }
            }
            if (ImGui::IsItemHovered() && !b.description.empty()) ImGui::SetTooltip("%s", b.description.c_str());
        }

        static constexpr SliderRow<Grass> kShape[] = {
            {"Blade width", "width_m", &Grass::width_m, 0.002f, 0.06f, "%.4f m", nullptr},
            {"Tip taper", "tip_taper", &Grass::tip_taper, 0.05f, 4.0f, "%.2f", "Small = blunt tip, large = needle"},
            {"Bend", "bend", &Grass::bend, 0.0f, 1.0f, "%.2f", "Curvature of the blade arc"},
            {"Rest lean", "rest_lean", &Grass::rest_lean, 0.0f, 1.0f, "%.2f", "How far every blade leans without wind"},
            {"Clump tightness", "clump_tightness", &Grass::clump_tightness, 0.0f, 1.0f, "%.2f", "Gathers roots into tussocks"},
            {"Clump size", "clump_size_m", &Grass::clump_size_m, 0.1f, 4.0f, "%.2f m", nullptr},
            {"Density", "density_per_m2", &Grass::density_per_m2, 0.0f, 200.0f, "%.0f /m2", nullptr},
        };
        section("Shape");
        height_range(ctx, e);
        for (const auto& row : kShape) slider(ctx, e, "GrassField", row);

        section("Colour");
        color(ctx, e, "Root", "root_color", &Grass::root_color);
        slider(ctx, e, "GrassField", SliderRow<Grass>{"Ground inherit", "root_ground_inherit", &Grass::root_ground_inherit,
                                                      0.0f, 1.0f, "%.2f", "1 = the root takes the terrain colour"});
        color(ctx, e, "Middle", "base_color", &Grass::base_color);
        color(ctx, e, "Tip", "tip_color", &Grass::tip_color);
        color(ctx, e, "Patches", "macro_color", &Grass::macro_color);
        slider(ctx, e, "GrassField", SliderRow<Grass>{"Patch strength", "macro_strength", &Grass::macro_strength, 0.0f,
                                                      1.0f, "%.2f", "Large-scale colour noise"});
        slider(ctx, e, "GrassField", SliderRow<Grass>{"Patch scale", "macro_scale_m", &Grass::macro_scale_m, 1.0f, 60.0f,
                                                      "%.1f m", nullptr});

        section("Light");
        slider(ctx, e, "GrassField", SliderRow<Grass>{"Backlight", "backlight", &Grass::backlight, 0.0f, 2.0f, "%.2f",
                                                      "Glow of blades seen against the sun"});
        color(ctx, e, "Backlight tint", "backlight_color", &Grass::backlight_color);
        slider(ctx, e, "GrassField", SliderRow<Grass>{"Translucency", "translucency", &Grass::translucency, 0.0f, 1.0f,
                                                      "%.2f", nullptr});
    }

    static void height_range(OverlayFrameContext& ctx, flecs::entity e) {
        const Grass before = e.get<Grass>();
        Grass next = before;
        label("Height min / max", "Metres");
        std::array<f32, 2> h{before.min_height_m, before.max_height_m};
        if (!ImGui::SliderFloat2("##height", h.data(), 0.02f, 2.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) return;
        // The end that moved pushes the other one along.
        if (h[0] != before.min_height_m) h[1] = (std::max)(h[0], h[1]);
        else h[0] = (std::min)(h[0], h[1]);
        next.min_height_m = h[0];
        next.max_height_m = h[1];
        commit(ctx, e, next, "/GrassField", before, next, "Grass height");
    }

    static void color(OverlayFrameContext& ctx, flecs::entity e, const char* text, const char* key,
                      std::array<f32, 3> Grass::*member) {
        Grass next = e.get<Grass>();
        const std::array<f32, 3> before = next.*member;
        ImGui::PushID(key);
        label(text, "Linear albedo");
        if (ImGui::ColorEdit3("##c", (next.*member).data(), ImGuiColorEditFlags_Float)) {
            for (f32& v : next.*member) v = (std::max)(v, 0.0f);
            commit(ctx, e, next, std::string("/GrassField/") + key, before, next.*member, text);
        }
        ImGui::PopID();
    }

    bool visible_ = false;
    bool loaded_ = false;
    std::vector<ecs::GrassBiome> biomes_;
};

class LensDropletsPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "lens_droplets"; }
    std::string_view title() const noexcept override { return "Lens Droplets"; }
    std::string_view category() const noexcept override { return "Render"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_) return;
        const ScopedPanelStyle style;
        if (begin_panel("Lens Droplets", &visible_, ctx, 400.0f, 1)) draw_body(ctx);
        ImGui::End();
    }

private:
    void draw_body(OverlayFrameContext& ctx) {
        flecs::entity e{};
        if (ctx.world != nullptr) {
            ctx.world->raw().each([&](flecs::entity v, const Volume&) { e = v; }); // the last one, as the renderer
        }
        if (!e.is_valid()) {
            ImGui::TextWrapped("This scene has no PostProcessVolume.");
            if (ctx.world != nullptr && button_row("Add volume", 1)) ctx.world->raw().entity("LensDroplets").set<Volume>({});
            return;
        }
        Volume next = e.get<Volume>();
        const bool before = next.lens_droplets_enabled;
        if (ImGui::Checkbox("Droplets on the lens", &next.lens_droplets_enabled)) {
            commit(ctx, e, next, "/PostProcessVolume/lens_droplets_enabled", before, next.lens_droplets_enabled,
                   "Lens droplets");
        }
        static constexpr SliderRow<Volume> kRows[] = {
            {"Amount", "lens_droplets_amount", &Volume::lens_droplets_amount, 0.0f, 2.0f, "%.2f", "Share of the rain that wets the lens"},
            {"Drop size", "lens_droplets_size", &Volume::lens_droplets_size, 0.25f, 4.0f, "%.2f", nullptr},
            {"Refraction", "lens_droplets_refraction", &Volume::lens_droplets_refraction, 0.0f, 3.0f, "%.2f", nullptr},
            {"Blur", "lens_droplets_blur", &Volume::lens_droplets_blur, 0.0f, 4.0f, "%.2f", nullptr},
            {"Highlight", "lens_droplets_highlight", &Volume::lens_droplets_highlight, 0.0f, 4.0f, "%.2f", nullptr},
            {"Trickle", "lens_droplets_trickle", &Volume::lens_droplets_trickle, 0.0f, 4.0f, "%.2f", "Speed and share of running drops"},
            {"Evaporation", "lens_droplets_evaporation_s", &Volume::lens_droplets_evaporation_s, 0.1f, 60.0f, "%.1f s", nullptr},
        };
        section("Look");
        for (const auto& row : kRows) slider(ctx, e, "PostProcessVolume", row);

        section("Event: camera.splash");
        const bool can_splash = next.lens_droplets_enabled && static_cast<bool>(ctx.camera_splash);
        ImGui::BeginDisabled(!can_splash);
        label("Intensity", nullptr);
        (void)ImGui::SliderFloat("##splash", &splash_, 0.05f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (button_row("Water splash", 2)) ctx.camera_splash("water", splash_);
        ImGui::SameLine();
        if (button_row("Dust", 2)) ctx.camera_splash("dust", splash_);
        ImGui::EndDisabled();
    }

    bool visible_ = false;
    f32 splash_ = 1.0f;
};

} // namespace

std::unique_ptr<IOverlayPanel> create_grass_biome_panel() { return std::make_unique<GrassBiomePanel>(); }
std::unique_ptr<IOverlayPanel> create_lens_droplets_panel() { return std::make_unique<LensDropletsPanel>(); }

} // namespace yr::editor_overlay
