// Item 215 (Phase E5): procedural SFX recipes and synthesizer (own design; the parameter set is the
// usual retro-synth vocabulary: oscillator, pitch slide, vibrato, arpeggio, repeat, envelope,
// filters, bit crush). Prompts map to recipes through keywords; the seed jitters a recipe.

#include "yunreal/audio_gen/sfx.hpp"

#include "yunreal/audio/procedural.hpp"
#include "yunreal/core/rng.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <numbers>

namespace yr::audio_gen {

namespace {

[[nodiscard]] SfxRecipe base_recipe(std::string_view name) {
    SfxRecipe r{.name = std::string(name)};
    if (name == "laser") {
        r = {.name = "laser", .wave = "saw", .base_hz = 1800.0f, .end_hz = 220.0f, .duty = 0.5f, .attack_s = 0.002f,
             .sustain_s = 0.05f, .decay_s = 0.18f, .lowpass_hz = 9000.0f, .lowpass_end_hz = 3000.0f};
    } else if (name == "coin") {
        r = {.name = "coin", .wave = "square", .base_hz = 988.0f, .end_hz = 988.0f, .arp_ratio = 1.335f, .arp_at_s = 0.07f,
             .duty = 0.5f, .attack_s = 0.002f, .sustain_s = 0.12f, .decay_s = 0.25f, .lowpass_hz = 8000.0f,
             .lowpass_end_hz = 8000.0f};
    } else if (name == "jump") {
        r = {.name = "jump", .wave = "square", .base_hz = 260.0f, .end_hz = 620.0f, .duty = 0.35f, .attack_s = 0.003f,
             .sustain_s = 0.08f, .decay_s = 0.15f, .lowpass_hz = 6000.0f, .lowpass_end_hz = 6000.0f};
    } else if (name == "powerup") {
        r = {.name = "powerup", .wave = "triangle", .base_hz = 300.0f, .end_hz = 1200.0f, .vibrato_hz = 12.0f,
             .vibrato_depth = 0.03f, .attack_s = 0.01f, .sustain_s = 0.35f, .decay_s = 0.3f, .lowpass_hz = 10000.0f,
             .lowpass_end_hz = 10000.0f, .repeat_hz = 6.0f};
    } else if (name == "explosion") {
        r = {.name = "explosion", .wave = "noise", .base_hz = 80.0f, .end_hz = 40.0f, .attack_s = 0.003f,
             .sustain_s = 0.15f, .decay_s = 1.1f, .lowpass_hz = 2500.0f, .lowpass_end_hz = 180.0f, .highpass_hz = 25.0f};
    } else if (name == "hit") {
        r = {.name = "hit", .wave = "noise", .base_hz = 160.0f, .end_hz = 60.0f, .noise_mix = 0.0f, .attack_s = 0.001f,
             .sustain_s = 0.02f, .decay_s = 0.16f, .lowpass_hz = 4000.0f, .lowpass_end_hz = 600.0f, .highpass_hz = 60.0f};
    } else if (name == "click") {
        r = {.name = "click", .wave = "sine", .base_hz = 2200.0f, .end_hz = 1400.0f, .attack_s = 0.0005f,
             .sustain_s = 0.004f, .decay_s = 0.03f, .lowpass_hz = 12000.0f, .lowpass_end_hz = 12000.0f, .highpass_hz = 200.0f};
    } else if (name == "beep") {
        r = {.name = "beep", .wave = "sine", .base_hz = 880.0f, .end_hz = 880.0f, .attack_s = 0.004f, .sustain_s = 0.12f,
             .decay_s = 0.05f, .lowpass_hz = 12000.0f, .lowpass_end_hz = 12000.0f};
    } else if (name == "alarm") {
        r = {.name = "alarm", .wave = "square", .base_hz = 700.0f, .end_hz = 1100.0f, .duty = 0.5f, .attack_s = 0.01f,
             .sustain_s = 1.2f, .decay_s = 0.1f, .lowpass_hz = 5000.0f, .lowpass_end_hz = 5000.0f, .repeat_hz = 2.5f};
    } else if (name == "whoosh") {
        r = {.name = "whoosh", .wave = "noise", .base_hz = 400.0f, .end_hz = 400.0f, .attack_s = 0.25f, .sustain_s = 0.05f,
             .decay_s = 0.35f, .lowpass_hz = 600.0f, .lowpass_end_hz = 5000.0f, .highpass_hz = 150.0f};
    } else if (name == "chime") {
        r = {.name = "chime", .wave = "sine", .base_hz = 1318.5f, .end_hz = 1318.5f, .arp_ratio = 1.5f, .arp_at_s = 0.12f,
             .attack_s = 0.002f, .sustain_s = 0.05f, .decay_s = 0.9f, .lowpass_hz = 12000.0f, .lowpass_end_hz = 12000.0f};
    } else if (name == "footstep") {
        r = {.name = "footstep", .wave = "proc", .proc_clip = "proc:footsteps?speed=1.6", .seconds = 1.6f};
    } else if (name == "wind") {
        r = {.name = "wind", .wave = "proc", .proc_clip = "proc:wind?strength=0.7", .seconds = 3.0f};
    } else if (name == "rain") {
        r = {.name = "rain", .wave = "proc", .proc_clip = "proc:rain?intensity=0.7", .seconds = 3.0f};
    } else if (name == "impact") {
        r = {.name = "impact", .wave = "proc", .proc_clip = "proc:impact", .seconds = 0.0f};
    }
    return r;
}

[[nodiscard]] std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

[[nodiscard]] f32 jitter(Rng& rng, f32 v, f32 amount) {
    return v * (1.0f + amount * (2.0f * rng.next_f32() - 1.0f));
}

} // namespace

const std::vector<SfxKeyword>& sfx_keywords() {
    static const std::vector<SfxKeyword> k = {
        {"laser", "laser", true},     {"zap", "laser", true},       {"shoot", "laser", true},
        {"blaster", "laser", true},   {"coin", "coin", true},       {"pickup", "coin", true},
        {"collect", "coin", true},    {"jump", "jump", true},       {"hop", "jump", true},
        {"power", "powerup", true},   {"upgrade", "powerup", true}, {"level up", "powerup", true},
        {"explosion", "explosion", false}, {"explode", "explosion", false}, {"blast", "explosion", false},
        {"boom", "explosion", false}, {"hit", "hit", false},        {"punch", "hit", false},
        {"thud", "hit", false},       {"click", "click", true},     {"ui", "click", true},
        {"button", "click", true},    {"beep", "beep", true},       {"blip", "beep", true},
        {"alarm", "alarm", true},     {"siren", "alarm", true},     {"whoosh", "whoosh", false},
        {"swoosh", "whoosh", false},  {"swing", "whoosh", false},   {"chime", "chime", true},
        {"bell", "chime", true},      {"ding", "chime", true},      {"footstep", "footstep", false},
        {"steps", "footstep", false}, {"wind", "wind", false},      {"rain", "rain", false},
        {"impact", "impact", false},  {"crash", "impact", false},
    };
    return k;
}

Result<SfxRecipe> recipe_from_prompt(std::string_view prompt, u64 seed) {
    const std::string p = lower(prompt);
    const SfxKeyword* best = nullptr;
    usize best_pos = std::string::npos;
    for (const auto& k : sfx_keywords()) {
        const usize pos = p.find(k.keyword);
        if (pos != std::string::npos && (best == nullptr || pos < best_pos)) {
            best = &k;
            best_pos = pos;
        }
    }
    if (best == nullptr) {
        std::string known;
        for (const auto& k : sfx_keywords()) known += (known.empty() ? "" : ", ") + k.keyword;
        return make_error(ErrorCode::InvalidArgument, "No SFX recipe matches the prompt; known keywords: " + known);
    }
    SfxRecipe r = base_recipe(best->recipe);
    // Modifiers.
    if (p.find("short") != std::string::npos || p.find("quick") != std::string::npos) r.decay_s *= 0.5f;
    if (p.find("long") != std::string::npos || p.find("big") != std::string::npos) r.decay_s *= 1.6f;
    if (p.find("low") != std::string::npos || p.find("deep") != std::string::npos) { r.base_hz *= 0.6f; r.end_hz *= 0.6f; }
    if (p.find("high") != std::string::npos) { r.base_hz *= 1.5f; r.end_hz *= 1.5f; }
    if (p.find("retro") != std::string::npos || p.find("8-bit") != std::string::npos || p.find("8 bit") != std::string::npos) r.bitcrush = 0.6f;
    if (seed != 0 && r.wave != "proc") {
        Rng rng(seed * 0x9E3779B97F4A7C15ull + 17);
        r.base_hz = jitter(rng, r.base_hz, 0.12f);
        r.end_hz = jitter(rng, r.end_hz, 0.12f);
        r.decay_s = jitter(rng, r.decay_s, 0.2f);
        r.sustain_s = jitter(rng, r.sustain_s, 0.2f);
        r.lowpass_end_hz = jitter(rng, r.lowpass_end_hz, 0.15f);
    }
    return r;
}

bool recipe_is_tonal(const SfxRecipe& recipe) {
    for (const auto& k : sfx_keywords()) {
        if (k.recipe == recipe.name) return k.tonal;
    }
    return recipe.wave != "noise" && recipe.wave != "proc" && recipe.noise_mix < 0.3f;
}

Result<audio::PcmSnapshot> render_sfx(const SfxRecipe& r, u32 sample_rate, u64 seed) {
    if (r.wave == "proc") {
        const f32 secs = r.seconds > 0.0f ? r.seconds : 1.0f;
        const auto* info = audio::find_procedural_preset(r.proc_clip.substr(5, r.proc_clip.find('?') - 5));
        const f32 len = (info && info->one_shot_seconds > 0.0f && r.seconds <= 0.0f) ? info->one_shot_seconds + 0.2f : secs;
        const f32 trig = r.name == "footstep" ? 2.0f : 0.0f;
        return audio::render_procedural(r.proc_clip + (r.proc_clip.find('?') == std::string::npos ? "?" : "&") +
                                            "seed=" + std::to_string(seed % 100000 + 1),
                                        len, sample_rate, 1, {}, trig);
    }
    const f32 total = r.seconds > 0.0f ? r.seconds : r.attack_s + r.sustain_s + r.decay_s;
    if (!(total > 0.0f) || total > 30.0f || !(r.base_hz > 0.0f) || !(r.end_hz > 0.0f)) {
        return make_error(ErrorCode::InvalidArgument, "SFX recipe needs 0 < length <= 30 s and positive pitches.");
    }
    const usize n = static_cast<usize>(total * static_cast<f32>(sample_rate));
    audio::PcmSnapshot out{.sample_rate = sample_rate, .channels = 1};
    out.samples.resize(n);
    Rng rng(seed == 0 ? 1 : seed);
    const f32 fs = static_cast<f32>(sample_rate);
    f64 phase = 0.0;
    f32 lp = 0.0f, hp_x = 0.0f, hp_y = 0.0f, noise_hold = 0.0f, brown = 0.0f;
    f64 noise_phase = 0.0;
    const f32 sweep_len = r.repeat_hz > 0.0f ? 1.0f / r.repeat_hz : total;
    for (usize i = 0; i < n; ++i) {
        const f32 t = static_cast<f32>(i) / fs;
        const f32 st = std::fmod(t, sweep_len) / sweep_len;
        f32 hz = r.base_hz * std::pow(r.end_hz / r.base_hz, st);
        if (r.arp_at_s > 0.0f && t >= r.arp_at_s) hz *= r.arp_ratio;
        if (r.vibrato_depth > 0.0f) hz *= 1.0f + r.vibrato_depth * std::sin(2.0f * std::numbers::pi_v<f32> * r.vibrato_hz * t);
        phase += hz / fs;
        phase -= std::floor(phase);
        const f32 ph = static_cast<f32>(phase);
        f32 s = 0.0f;
        if (r.wave == "square") {
            s = ph < r.duty ? 0.7f : -0.7f;
        } else if (r.wave == "saw") {
            s = 0.7f * (2.0f * ph - 1.0f);
        } else if (r.wave == "triangle") {
            s = 0.9f * (ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph);
        } else if (r.wave == "sine") {
            s = 0.8f * std::sin(2.0f * std::numbers::pi_v<f32> * ph);
        } else { // noise: sample-and-hold at ~8x the pitch mixed with brown noise for body
            noise_phase += 8.0 * hz / fs;
            if (noise_phase >= 1.0) {
                noise_phase -= std::floor(noise_phase);
                noise_hold = 2.0f * rng.next_f32() - 1.0f;
            }
            brown = std::clamp(brown * 0.98f + 0.12f * (2.0f * rng.next_f32() - 1.0f), -1.0f, 1.0f);
            s = 0.6f * (2.0f * rng.next_f32() - 1.0f) + 0.3f * noise_hold + 0.6f * brown;
        }
        if (r.noise_mix > 0.0f) s = s * (1.0f - r.noise_mix) + r.noise_mix * (2.0f * rng.next_f32() - 1.0f);
        if (r.bitcrush > 0.0f) {
            const f32 steps = 4.0f + (1.0f - r.bitcrush) * 60.0f;
            s = std::round(s * steps) / steps;
        }
        // Envelope.
        f32 env = 1.0f;
        if (t < r.attack_s) env = t / (std::max)(r.attack_s, 1e-5f);
        else if (t > r.attack_s + r.sustain_s) env = std::exp(-5.0f * (t - r.attack_s - r.sustain_s) / (std::max)(r.decay_s, 1e-4f));
        // Filters (one-pole low-pass sweep, one-pole high-pass).
        const f32 lp_hz = std::clamp(r.lowpass_hz * std::pow(r.lowpass_end_hz / r.lowpass_hz, t / total), 20.0f, fs * 0.45f);
        const f32 a = 1.0f - std::exp(-2.0f * std::numbers::pi_v<f32> * lp_hz / fs);
        lp += a * (s - lp);
        const f32 rc = std::exp(-2.0f * std::numbers::pi_v<f32> * r.highpass_hz / fs);
        hp_y = rc * (hp_y + lp - hp_x);
        hp_x = lp;
        out.samples[i] = hp_y * env;
    }
    return out;
}

} // namespace yr::audio_gen
