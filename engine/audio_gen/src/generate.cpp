// Item 215 (Phase E5): gated generation loop and generation cache.

#include "yunreal/audio_gen/generate.hpp"

#include "yunreal/audio_gen/model_cache.hpp"

#include <glaze/glaze.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <functional>

namespace yr::audio_gen {

namespace fs = std::filesystem;

namespace {

constexpr const char* kCacheVersion = "e5v1";

// Raw model output: only what normalisation would hide (silence, clipping inside the model).
[[nodiscard]] bool raw_ok(const WavGateReport& r) {
    return std::ranges::none_of(r.failures, [](const std::string& f) {
        return f == "silent" || f == "mostly_silent" || f == "clipped" || f == "empty";
    });
}

[[nodiscard]] std::string key_of(const std::string& text) {
    return sha256_hex(std::span(reinterpret_cast<const u8*>(text.data()), text.size())).substr(0, 32);
}

[[nodiscard]] bool load_cached(const std::string& key, GeneratedAudio& out, const WavGateOptions& gate) {
    const fs::path p = audio_cache_root() / (key + ".wav");
    std::error_code ec;
    if (!fs::exists(p, ec)) return false;
    auto pcm = read_wav(p);
    if (!pcm) return false;
    const WavGateReport r = verify_pcm(*pcm, gate);
    if (!r.pass) return false;
    out.pcm = std::move(*pcm);
    out.pass = true;
    out.cache_hit = true;
    out.attempts.push_back({.index = 0, .final_report = r, .pass = true});
    return true;
}

void store_cached(const std::string& key, const audio::PcmSnapshot& pcm) {
    std::error_code ec;
    fs::create_directories(audio_cache_root(), ec);
    (void)write_wav(audio_cache_root() / (key + ".wav"), pcm, false);
}

void fill_tts(TtsResult& t, SpeechText&& text, std::vector<SpeechSpan>&& spans, f64 align_ms) {
    t.phonemes = std::move(text.phonemes);
    t.tokens = text.tokens;
    t.dropped_symbols = text.dropped_symbols;
    t.unknown_words = std::move(text.unknown_words);
    t.spans = std::move(spans);
    t.align_ms = align_ms;
}

// Shared loop: render(attempt) -> raw PCM; judged raw and finished.
Result<GeneratedAudio> gated(const std::string& key, const WavGateOptions& gate, const GenerateOptions& o,
                             const std::function<Result<audio::PcmSnapshot>(GateAttempt&)>& render) {
    GeneratedAudio out{.cache_key = key};
    const bool injecting = !o.inject_faults.empty();
    if (o.use_cache && !injecting && load_cached(key, out, gate)) return out;
    const u32 n = std::clamp(o.max_attempts, 1u, 8u);
    for (u32 i = 0; i < n; ++i) {
        GateAttempt a{.index = i};
        auto raw = render(a);
        if (!raw) return std::unexpected(raw.error());
        const std::string fault = i < o.inject_faults.size() ? o.inject_faults[i] : std::string{};
        if (fault == "silence" || fault == "clip") inject_fault(*raw, fault);
        a.raw = verify_pcm(*raw, gate);
        audio::PcmSnapshot fin = std::move(*raw);
        finish_pcm(fin, o.peak_dbfs);
        if (fault == "over_level") inject_fault(fin, fault);
        a.injected = fault;
        a.final_report = verify_pcm(fin, gate);
        a.pass = raw_ok(a.raw) && a.final_report.pass;
        out.attempts.push_back(a);
        out.pcm = std::move(fin);
        if (a.pass) {
            out.pass = true;
            if (o.use_cache && !injecting) store_cached(key, out.pcm);
            break;
        }
    }
    return out;
}

} // namespace

void inject_fault(audio::PcmSnapshot& pcm, std::string_view fault) {
    if (fault == "silence") {
        for (f32& s : pcm.samples) s *= 1e-4f; // -80 dB: a model that "answered" with near silence
    } else if (fault == "clip") {
        f32 peak = 0.0f;
        for (f32 s : pcm.samples) peak = (std::max)(peak, std::abs(s));
        const f32 g = peak > 1e-6f ? 4.0f / peak : 1.0f; // 12 dB into the clipper
        for (f32& s : pcm.samples) s = std::clamp(s * g, -1.0f, 1.0f);
    } else if (fault == "over_level") {
        for (f32& s : pcm.samples) s *= 3.98f; // +12 dB, kept beyond full scale in a float WAV
    }
}

Result<GeneratedAudio> generate_sfx(const SfxRecipe& recipe, u64 seed, const GenerateOptions& o) {
    WavGateOptions gate{.tonal = recipe_is_tonal(recipe)};
    const std::string key = key_of(std::format(
        "{}|sfx|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}", kCacheVersion, recipe.name, recipe.wave,
        recipe.proc_clip, recipe.base_hz, recipe.end_hz, recipe.vibrato_hz, recipe.vibrato_depth, recipe.arp_ratio,
        recipe.arp_at_s, recipe.duty, recipe.noise_mix, recipe.attack_s, recipe.sustain_s, recipe.decay_s, recipe.lowpass_hz,
        recipe.lowpass_end_hz, recipe.highpass_hz, recipe.repeat_hz, recipe.bitcrush, recipe.seconds, seed, o.peak_dbfs));
    auto out = gated(key, gate, o, [&](GateAttempt& a) {
        a.seed = seed + a.index * 7919ull; // next variation on a retry
        return render_sfx(recipe, 48000, a.seed);
    });
    if (out) out->recipe = recipe;
    return out;
}

Result<GeneratedAudio> generate_sfx_v2(const SfxPresetV2& preset, u64 seed, const GenerateOptions& o) {
    std::string json, materials;
    (void)glz::write_json(preset, json);
    (void)glz::write_json(modal_materials(), materials); // material edits change the sound too
    json += materials;
    const std::string key = key_of(std::format("{}|sfx|{}|{}|{}", o.sfx_v21 ? "f1v21" : "f1v2", seed, o.peak_dbfs, json));
    auto out = gated(key, WavGateOptions{.tonal = preset.tonal}, o, [&](GateAttempt& a) {
        a.seed = seed + a.index * 7919ull;
        return render_sfx_v2(preset, 48000, a.seed, o.sfx_v21);
    });
    if (out) out->preset = preset;
    return out;
}

Result<GeneratedAudio> generate_speech(KokoroTts& tts, const TtsRequest& request, const std::string& model_hash,
                                       const GenerateOptions& o) {
    const std::string key = key_of(std::format("{}|tts|{}|{}|{}|{}|{}|{}", kCacheVersion, model_hash, request.voice,
                                               request.speed, request.g2p.spell_unknown, o.peak_dbfs, request.text));
    const bool caching = o.use_cache && o.inject_faults.empty();
    const auto text_of = [&] { return tts.phonemize(request); };
    if (caching) {
        if (auto hit = load_speech(audio_cache_root(), key, text_of)) {
            const WavGateReport r = verify_pcm(hit->pcm, WavGateOptions{});
            if (r.pass) {
                GeneratedAudio out{.pcm = std::move(hit->pcm), .pass = true, .cache_hit = true, .realigned = hit->realigned,
                                   .cache_key = key};
                out.attempts.push_back({.index = 0, .final_report = r, .pass = true});
                fill_tts(out.tts, std::move(hit->meta.text), std::move(hit->meta.spans), hit->align_ms);
                out.tts.audio_s = hit->meta.audio_s;
                return out;
            }
        }
    }
    TtsResult last;
    GenerateOptions uncached = o; // the bundle below replaces the plain WAV cache of gated()
    uncached.use_cache = false;
    auto out = gated(key, WavGateOptions{}, uncached, [&](GateAttempt& a) -> Result<audio::PcmSnapshot> {
        static constexpr f32 kNudge[] = {1.0f, 0.97f, 1.03f, 0.94f, 1.06f, 0.92f, 1.08f, 0.9f};
        TtsRequest r = request;
        r.speed = std::clamp(request.speed * kNudge[(std::min)(a.index, 7u)], 0.5f, 2.0f);
        a.speed = r.speed;
        auto res = tts.synthesize(r);
        if (!res) return std::unexpected(res.error());
        audio::PcmSnapshot pcm = std::move(res->pcm);
        last = std::move(*res);
        return pcm;
    });
    if (!out) return out;
    out->tts = std::move(last);
    if (caching && out->pass) {
        const SpeechText text{out->tts.phonemes, out->tts.tokens, out->tts.dropped_symbols, out->tts.unknown_words};
        if (auto stored = store_speech(audio_cache_root(), key, out->pcm, text)) {
            out->tts.spans = std::move(stored->meta.spans);
            out->tts.align_ms = stored->align_ms;
            return out;
        } else {
            spdlog::warn("Speech cache not written: {}", describe(stored.error()));
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (auto spans = align_speech(out->tts.phonemes, out->pcm)) out->tts.spans = std::move(*spans);
    out->tts.align_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

} // namespace yr::audio_gen
