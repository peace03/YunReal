// Item 219 (Phase F1): v2 presets. Material and recipe JSON files (engine/audio_gen/presets) are
// embedded at configure time (sfx2_presets_embedded.cpp, generated) and parsed once; JSON text or a
// folder can add or replace presets at run time. Prompts map to recipes by keyword; the seed
// jitters levels, pitches, decays, sizes and strike positions within the recipe's `jitter`.

#include "sfx2_internal.hpp"

#include "sfx2_dsp.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <span>
#include <sstream>

namespace yr::audio_gen {

namespace detail2 {
struct EmbeddedPreset {
    const char* path;
    const char* json;
};
std::span<const EmbeddedPreset> embedded_presets(); // generated
} // namespace detail2

namespace {

using namespace detail2;

constexpr glz::opts kStrict{.error_on_unknown_keys = true};

struct Registry {
    std::vector<ModalMaterial> materials;
    std::vector<SfxPresetV2> presets;
};

[[nodiscard]] Result<std::string> add_json(Registry& r, std::string_view json) {
    const bool recipe = json.find("\"layers\"") != std::string_view::npos;
    if (recipe) {
        SfxPresetV2 p{};
        if (auto ec = glz::read<kStrict>(p, json); ec) {
            return make_error(ErrorCode::ParseError, "Invalid v2 SFX preset JSON.", glz::format_error(ec, json));
        }
        if (p.name.empty() || p.layers.empty() || !(p.seconds > 0.0f) || p.seconds > 30.0f) {
            return make_error(ErrorCode::InvalidArgument, "v2 SFX preset needs a name, layers and 0 < seconds <= 30.", p.name);
        }
        std::erase_if(r.presets, [&](const SfxPresetV2& o) { return o.name == p.name; });
        r.presets.push_back(std::move(p));
        return r.presets.back().name;
    }
    ModalMaterial m{};
    if (auto ec = glz::read<kStrict>(m, json); ec) {
        return make_error(ErrorCode::ParseError, "Invalid modal material JSON.", glz::format_error(ec, json));
    }
    if (m.name.empty() || !(m.base_hz > 0.0f) || !(m.ref_size_m > 0.0f) || !(m.ref_mass_kg > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Modal material needs a name and positive base_hz / ref_size_m / ref_mass_kg.", m.name);
    }
    std::erase_if(r.materials, [&](const ModalMaterial& o) { return o.name == m.name; });
    r.materials.push_back(std::move(m));
    return r.materials.back().name;
}

[[nodiscard]] Registry& registry() {
    static Registry r = [] {
        Registry init;
        for (const EmbeddedPreset& e : embedded_presets()) {
            if (!std::string_view(e.path).starts_with("formant/")) (void)add_json(init, e.json); // formant_presets.cpp
        }
        return init;
    }();
    return r;
}

std::mutex& registry_mutex() {
    static std::mutex m;
    return m;
}

[[nodiscard]] std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] f32 jit(Rng& rng, f32 v, f32 amount) { return v * (1.0f + amount * dsp2::white(rng)); }

void jitter_preset(SfxPresetV2& p, u64 seed) {
    Rng rng(seed * 0x9E3779B97F4A7C15ull + 0x219u);
    const f32 j = p.jitter;
    for (SfxLayer& l : p.layers) {
        l.level = jit(rng, l.level, j);
        l.hz = jit(rng, l.hz, j);
        l.end_hz = jit(rng, l.end_hz, j);
        l.decay_ms = jit(rng, l.decay_ms, 1.5f * j);
        l.sweep_ms = jit(rng, l.sweep_ms, 1.5f * j);
        l.size = jit(rng, l.size, j);
        l.speed = jit(rng, l.speed, 2.0f * j);
        l.strength = std::clamp(jit(rng, l.strength, j), 0.0f, 1.0f);
        l.position = std::clamp(l.position + 3.0f * j * dsp2::white(rng), 0.05f, 0.95f);
        l.velocity = jit(rng, l.velocity, j);
        l.end_velocity = jit(rng, l.end_velocity, j);
        l.rate_hz = jit(rng, l.rate_hz, j);
        l.interval_ms = jit(rng, l.interval_ms, j);
        if (l.at_s > 0.0f) l.at_s = jit(rng, l.at_s, 0.5f * j);
    }
    p.fx.drive = jit(rng, p.fx.drive, j);
}

void apply_modifiers(SfxPresetV2& p, const std::string& prompt, std::string_view matched) {
    const auto has = [&](std::string_view w) { return prompt.find(w) != std::string::npos && matched.find(w) == std::string_view::npos; };
    for (SfxLayer& l : p.layers) {
        if (has("short") || has("quick")) l.decay_ms *= 0.6f;
        if (has("long")) l.decay_ms *= 1.5f;
        if (has("big") || has("heavy") || has("large")) { l.size = (l.size > 0.0f ? l.size : 0.5f) * 1.5f; l.decay_ms *= 1.3f; }
        if (has("small") || has("tiny") || has("light ")) { l.size = (l.size > 0.0f ? l.size : 0.5f) * 0.6f; l.hz *= 1.25f; l.end_hz *= 1.25f; }
        if (has("low") || has("deep")) { l.hz *= 0.7f; l.end_hz *= 0.7f; if (l.size > 0.0f) l.size *= 1.3f; }
        if (has("high")) { l.hz *= 1.4f; l.end_hz *= 1.4f; if (l.size > 0.0f) l.size *= 0.75f; }
        if (l.type == "modal" || l.type == "friction" || l.type == "scrape" || (l.type == "grains" && l.grain == "modal")) {
            static constexpr std::pair<std::string_view, std::string_view> kMat[] = {
                {"metal", "metal"}, {"steel", "metal"}, {"iron", "metal"}, {"wood", "wood"}, {"glass", "glass"},
                {"stone", "stone"}, {"rock", "stone"}, {"concrete", "concrete"}, {"brass", "casing"}};
            for (const auto& [word, mat] : kMat) {
                if (has(word) && find_modal_material(mat) != nullptr) {
                    l.material = std::string(mat);
                    break;
                }
            }
        }
    }
    if (has("long")) p.seconds = (std::min)(p.seconds * 1.4f, 12.0f);
    if (has("short") || has("quick")) p.seconds = (std::max)(p.seconds * 0.75f, 0.05f);
    if (has("indoor") || has("room") || has("hall") || has("tunnel")) p.fx.room_wet = (std::max)(p.fx.room_wet, 0.35f);
}

} // namespace

const std::vector<ModalMaterial>& modal_materials() { return registry().materials; }

const ModalMaterial* find_modal_material(std::string_view name) {
    for (const auto& m : registry().materials) {
        if (m.name == name) return &m;
    }
    return nullptr;
}

const std::vector<SfxPresetV2>& sfx_v2_presets() { return registry().presets; }

const SfxPresetV2* find_sfx_v2_preset(std::string_view name) {
    for (const auto& p : registry().presets) {
        if (p.name == name) return &p;
    }
    return nullptr;
}

Result<std::string> load_sfx_v2_preset_json(std::string_view json) {
    std::scoped_lock lock(registry_mutex());
    return add_json(registry(), json);
}

Result<u32> load_sfx_v2_preset_dir(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return make_error(ErrorCode::NotFound, "Preset folder not found.", dir.string());
    u32 n = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (!e.is_regular_file() || e.path().extension() != ".json") continue;
        if (e.path().parent_path().filename() == "formant") continue; // vocal presets are not v2 recipes
        std::ifstream f(e.path(), std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        auto r = load_sfx_v2_preset_json(ss.str());
        if (!r) return std::unexpected(r.error());
        ++n;
    }
    return n;
}

std::string modal_material_to_json(const ModalMaterial& m) {
    std::string out;
    (void)glz::write<glz::opts{.prettify = true}>(m, out);
    return out;
}

Result<SfxPresetV2> sfx_v2_from_prompt(std::string_view prompt, u64 seed) {
    const std::string p = lower(prompt);
    const SfxPresetV2* best = nullptr;
    usize best_pos = std::string::npos, best_len = 0;
    std::string matched;
    for (const auto& preset : sfx_v2_presets()) {
        for (const auto& k : preset.keywords) {
            const usize pos = p.find(k);
            if (pos == std::string::npos) continue;
            if (best == nullptr || pos < best_pos || (pos == best_pos && k.size() > best_len)) {
                best = &preset;
                best_pos = pos;
                best_len = k.size();
                matched = k;
            }
        }
    }
    if (best == nullptr) {
        std::string known;
        for (const auto& preset : sfx_v2_presets()) {
            for (const auto& k : preset.keywords) known += (known.empty() ? "" : ", ") + k;
        }
        return make_error(ErrorCode::InvalidArgument, "No v2 SFX preset matches the prompt; known keywords: " + known);
    }
    SfxPresetV2 out = *best;
    apply_modifiers(out, p, matched);
    if (seed != 0) jitter_preset(out, seed);
    return out;
}

} // namespace yr::audio_gen
