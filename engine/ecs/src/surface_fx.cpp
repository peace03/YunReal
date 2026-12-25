// Phase I-4: checks and mask math of SurfaceFx / ScreenFx (no GPU).
#include "yunreal/ecs/surface_fx.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace yr::ecs {

namespace {

/// Collects the first problem, so the checks below read as a flat list.
struct Checker {
    std::string error;

    void range(const char* name, f32 v, f32 lo, f32 hi) {
        if (!error.empty() || (std::isfinite(v) && v >= lo && v <= hi)) return;
        error = std::string(name) + " must be " + trim(lo) + " to " + trim(hi) + ".";
    }
    template <usize N>
    void range(const char* name, const std::array<f32, N>& v, f32 lo, f32 hi) {
        for (const f32 x : v) range(name, x, lo, hi);
    }
    void one_of(const char* name, std::string_view v, std::initializer_list<std::string_view> allowed) {
        if (!error.empty() || std::ranges::find(allowed, v) != allowed.end()) return;
        error = std::string(name) + " must be one of:";
        for (const auto a : allowed) error += " " + std::string(a);
        error += ".";
    }
    void resolution(const char* name, u32 v) {
        if (!error.empty() || v == 32u || v == 64u || v == 128u || v == 256u) return;
        error = std::string(name) + " must be 32, 64, 128 or 256.";
    }
    void rect(const char* name, const std::array<f32, 4>& r) {
        range(name, r, 0.0f, 1.0f);
        if (error.empty() && !(r[0] < r[2] && r[1] < r[3])) error = std::string(name) + " must be x0 < x1 and y0 < y1.";
    }
    [[nodiscard]] Result<void> result() const {
        if (error.empty()) return {};
        return make_error(ErrorCode::InvalidArgument, error);
    }

private:
    [[nodiscard]] static std::string trim(f32 v) {
        std::string s = std::to_string(v);
        s.erase(s.find_last_not_of('0') + 1u);
        if (s.ends_with('.')) s.pop_back();
        return s;
    }
};

} // namespace

Result<void> validate_surface_fx(const SurfaceFx& fx) {
    Checker c;
    const DissolveFx& d = fx.dissolve;
    c.range("dissolve.progress", d.progress, 0.0f, 1.0f);
    c.one_of("dissolve.mask", d.mask, {"noise", "fluid", "sweep", "radial", "cutaway"});
    c.one_of("dissolve.space", d.space, {"object", "world", "uv"});
    c.range("dissolve.noise_scale_m", d.noise_scale_m, 0.001f, 100.0f);
    c.range("dissolve.noise_amount", d.noise_amount, 0.0f, 1.0f);
    c.range("dissolve.direction", d.direction, -1.0e3f, 1.0e3f);
    c.range("dissolve.origin", d.origin, -1.0e5f, 1.0e5f);
    c.range("dissolve.radius_m", d.radius_m, 0.01f, 100.0f);
    c.range("dissolve.edge_width", d.edge_width, 0.0f, 1.0f);
    c.range("dissolve.edge_color", d.edge_color, 0.0f, 100.0f);
    c.range("dissolve.edge_intensity", d.edge_intensity, 0.0f, 1000.0f);
    c.range("dissolve.stealth", d.stealth, 0.0f, 1.0f);
    c.range("dissolve.stealth_refraction", d.stealth_refraction, 0.0f, 1.0f);
    const FluidSurfaceFx& f = fx.fluid;
    c.one_of("fluid.source", f.source, {"ink", "smoke", "fire"});
    c.range("fluid.viscosity", f.viscosity, 0.0f, 1.0f);
    c.range("fluid.speed", f.speed, 0.0f, 10.0f);
    c.resolution("fluid.resolution", f.resolution);
    c.range("fluid.color_a", f.color_a, 0.0f, 100.0f);
    c.range("fluid.color_b", f.color_b, 0.0f, 100.0f);
    c.range("fluid.intensity", f.intensity, 0.0f, 1000.0f);
    c.range("fluid.opacity", f.opacity, 0.0f, 1.0f);
    c.range("fluid.tiling", f.tiling, 0.001f, 1000.0f);
    c.range("fluid.scroll", f.scroll, -10.0f, 10.0f);
    c.one_of("fluid.space", f.space, {"uv", "object", "world"});
    c.range("fluid.fresnel", f.fresnel, 0.0f, 1.0f);
    const SeeThroughFx& s = fx.see_through;
    c.range("see_through.color", s.color, 0.0f, 100.0f);
    c.range("see_through.intensity", s.intensity, 0.0f, 1000.0f);
    c.range("see_through.opacity", s.opacity, 0.0f, 1.0f);
    c.range("see_through.radius", s.radius, 0.0f, 4.0f);
    c.range("see_through.center", s.center, -1.0f, 2.0f);
    return c.result();
}

Result<void> validate_screen_fx(const ScreenFx& fx) {
    Checker c;
    const RevealFx& r = fx.reveal;
    c.range("reveal.progress", r.progress, 0.0f, 1.0f);
    c.one_of("reveal.layer", r.layer, {"scene", "ui"});
    c.one_of("reveal.mask", r.mask, {"noise", "fluid", "sweep", "radial"});
    c.one_of("reveal.cover", r.cover, {"color", "snapshot", "fluid", "scan"});
    c.range("reveal.cover_color", r.cover_color, 0.0f, 1.0f);
    c.range("reveal.noise_scale", r.noise_scale, 0.001f, 4.0f);
    c.range("reveal.noise_amount", r.noise_amount, 0.0f, 1.0f);
    c.range("reveal.angle_deg", r.angle_deg, -360.0f, 360.0f);
    c.range("reveal.center", r.center, -1.0f, 2.0f);
    c.range("reveal.edge_width", r.edge_width, 0.0f, 1.0f);
    c.range("reveal.edge_color", r.edge_color, 0.0f, 100.0f);
    c.range("reveal.edge_intensity", r.edge_intensity, 0.0f, 100.0f);
    const DistortionFx& d = fx.distortion;
    c.one_of("distortion.kind", d.kind, {"heat", "underwater", "glass"});
    c.one_of("distortion.layer", d.layer, {"scene", "all"});
    c.range("distortion.strength", d.strength, 0.0f, 1.0f);
    c.range("distortion.scale", d.scale, 0.05f, 20.0f);
    c.range("distortion.speed", d.speed, 0.0f, 10.0f);
    c.range("distortion.dispersion", d.dispersion, 0.0f, 1.0f);
    c.rect("distortion.rect", d.rect);
    c.range("distortion.softness", d.softness, 0.0f, 1.0f);
    c.range("distortion.tint", d.tint, 0.0f, 1.0f);
    c.range("distortion.tint_amount", d.tint_amount, 0.0f, 1.0f);
    const FluidBackdropFx& b = fx.backdrop;
    c.one_of("backdrop.source", b.source, {"ink", "smoke", "fire"});
    c.range("backdrop.viscosity", b.viscosity, 0.0f, 1.0f);
    c.range("backdrop.speed", b.speed, 0.0f, 10.0f);
    c.resolution("backdrop.resolution", b.resolution);
    c.range("backdrop.color_a", b.color_a, 0.0f, 1.0f);
    c.range("backdrop.color_b", b.color_b, 0.0f, 1.0f);
    c.range("backdrop.opacity", b.opacity, 0.0f, 1.0f);
    c.range("backdrop.tiling", b.tiling, 0.05f, 50.0f);
    c.rect("backdrop.rect", b.rect);
    c.range("backdrop.softness", b.softness, 0.0f, 1.0f);
    const FxTransition& t = fx.transition;
    c.range("transition.duration_s", t.duration_s, 0.05f, 30.0f);
    c.one_of("transition.mask", t.mask, {"noise", "fluid", "sweep", "radial"});
    c.range("transition.refraction", t.refraction, 0.0f, 1.0f);
    c.range("transition.noise_amount", t.noise_amount, 0.0f, 1.0f);
    c.range("transition.edge_width", t.edge_width, 0.0f, 1.0f);
    c.range("transition.edge_color", t.edge_color, 0.0f, 100.0f);
    c.range("transition.edge_intensity", t.edge_intensity, 0.0f, 100.0f);
    c.range("transition.center", t.center, -1.0f, 2.0f);
    return c.result();
}

FxThreshold fx_threshold(f32 progress, f32 edge_width) noexcept {
    const f32 p = std::isfinite(progress) ? std::clamp(progress, 0.0f, 1.0f) : 0.0f;
    const f32 w = std::isfinite(edge_width) ? std::clamp(edge_width, 1.0e-4f, 1.0f) : 1.0e-4f;
    return {.t = p * (1.001f + w) - w, .band = w}; // past 1 at the end: a mask value of 1 goes too
}

} // namespace yr::ecs
