// Phase G3-b: vocal presets (engine/audio_gen/presets/formant, embedded) and the "formant:" clip grammar.

#include "yunreal/audio_gen/formant.hpp"

#include "clip_params.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <span>

namespace yr::audio_gen {

namespace detail2 {
struct EmbeddedPreset {
    const char* path;
    const char* json;
};
std::span<const EmbeddedPreset> embedded_presets(); // generated
} // namespace detail2

namespace {

constexpr glz::opts kStrict{.error_on_unknown_keys = true};

} // namespace

Result<VocalPreset> parse_vocal_preset(std::string_view json) {
    VocalPreset p;
    if (auto ec = glz::read<kStrict>(p, json); ec) {
        return make_error(ErrorCode::ParseError, "Invalid vocal preset JSON.", glz::format_error(ec, json));
    }
    static constexpr std::string_view kKnown[] = {"a", "e", "i", "o", "u", "schwa", "m"};
    for (const VocalKey& k : p.keys) {
        if (!(k.f0 > 0.0f) || (k.f1 > 0.0f && !(k.f2 > 0.0f && k.f3 > 0.0f)) ||
            (k.f1 <= 0.0f && std::ranges::find(kKnown, k.vowel) == std::end(kKnown))) {
            return make_error(ErrorCode::InvalidArgument, "Vocal key needs f0 > 0 and a known vowel (or f1, f2, f3).", p.name + ": " + k.vowel);
        }
    }
    if (p.name.empty() || p.keys.empty() || !std::ranges::is_sorted(p.keys, {}, &VocalKey::at)) {
        return make_error(ErrorCode::InvalidArgument, "Vocal preset needs a name and keys in time order.", p.name);
    }
    return p;
}

const std::vector<VocalPreset>& vocal_presets() {
    static const std::vector<VocalPreset> presets = [] {
        std::vector<VocalPreset> out;
        for (const auto& e : detail2::embedded_presets()) {
            if (!std::string_view(e.path).starts_with("formant/")) continue;
            if (auto p = parse_vocal_preset(e.json)) out.push_back(std::move(*p));
        }
        return out;
    }();
    return presets;
}

const VocalPreset* find_vocal_preset(std::string_view name) {
    const auto& all = vocal_presets();
    const auto it = std::ranges::find(all, name, &VocalPreset::name);
    return it == all.end() ? nullptr : &*it;
}

Result<VocalPreset> vocal_from_prompt(std::string_view prompt) {
    std::string low(prompt);
    for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const VocalPreset* best = nullptr;
    usize best_pos = std::string::npos;
    std::string known;
    for (const VocalPreset& p : vocal_presets()) {
        usize pos = low.find(p.name);
        for (const auto& k : p.keywords) pos = (std::min)(pos, low.find(k));
        if (pos < best_pos) best = &p, best_pos = pos;
        known += (known.empty() ? "" : ", ") + p.name;
    }
    if (best == nullptr) return make_error(ErrorCode::InvalidArgument, "No vocal preset matches the prompt; presets: " + known);
    return *best;
}

Result<VocalClip> parse_vocal_clip(std::string_view clip) {
    if (clip.starts_with("formant:")) clip.remove_prefix(8);
    const std::string_view name = clip.substr(0, clip.find('?'));
    const VocalPreset* base = find_vocal_preset(name);
    if (base == nullptr) return make_error(ErrorCode::InvalidArgument, "Unknown vocal preset.", std::string(name));
    VocalClip out{.preset = *base};
    VocalPreset& p = out.preset;
    auto r = detail2::parse_clip(clip, [&](std::string_view k, f64 v) {
        const f32 f = static_cast<f32>(v);
        if (k == "seed") out.seed = detail2::to_seed(v);
        else if (k == "pitch" && f > 0.0f) for (VocalKey& key : p.keys) key.f0 *= f;
        else if (k == "tract") p.tract_cm = f;
        else if (k == "seconds") p.seconds = f;
        else if (k == "growl") p.growl = std::clamp(f, 0.0f, 1.0f);
        else if (k == "breath") for (VocalKey& key : p.keys) key.breath = (std::max)(f, 0.0f);
        else if (k == "jitter") p.jitter = std::clamp(f, 0.0f, 0.3f);
        else if (k == "shimmer") p.shimmer = std::clamp(f, 0.0f, 1.0f);
        else if (k == "sub") p.subharmonic = std::clamp(f, 0.0f, 1.0f);
        else return false;
        return true;
    });
    if (!r) return std::unexpected(r.error());
    return out;
}

} // namespace yr::audio_gen
