// Item 219 (Phase F1): audio.modal_impact (physically based modal impact, one-shot synthesis bench) and
// audio.modal_fit (Analysis-by-Synthesis of a material preset from its dense physical reference).
// Only with YR_ENABLE_AUDIO_GEN.

#include "mcp_audio_gen_internal.hpp"

#include "yunreal/audio_gen/sfx_v2.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace yr::ai_bridge {

namespace audio_gen_detail {

struct ModalParams {
    std::string material = "metal";
    f32 impulse = 5.0f;
    f32 speed = 2.0f;
    f32 mass = 0.0f;
    f32 size = 0.0f;
    f32 position = 0.31f;
    f32 strength = -1.0f;
    u32 modes = 0;
    u64 seed = 1;
    bool v21 = false;    ///< item 226: v2.1 one-shot options
    std::string output_path;
    u32 bench_runs = 0;  ///< > 0: time render_modal_impact this many times (warm)
};

struct ModalBench {
    u32 runs = 0;
    f64 p50_ms = 0.0;  ///< whole one-shot (bank + every sample of the tail)
    f64 p99_ms = 0.0;
    f64 max_ms = 0.0;
    f64 min_ms = 0.0;
    // Streaming path (runtime): the event = ModalVoice::create + the first 512-frame block.
    f64 event_p50_ms = 0.0;
    f64 event_p99_ms = 0.0;
    f64 block512_p50_ms = 0.0;  ///< each later 512-frame block (10.7 ms of audio)
    f64 block512_p99_ms = 0.0;
    f64 block512_max_ms = 0.0;
};

struct ModalResponse {
    std::string wav;
    std::string material;
    u32 modes = 0;
    f32 seconds = 0.0f;
    f32 contact_ms = 0.0f;
    f32 strength = 0.0f;
    f32 lowest_hz = 0.0f;
    f32 highest_hz = 0.0f;
    bool avx2 = false;
    f64 render_ms = 0.0;
    ModalBench bench;
    ag::WavGateReport gate;
};

struct FitParams {
    std::string material = "metal";
    u32 reference_modes = 256;
    u32 max_modes = 64;
    f32 seconds = 2.0f;
    bool apply = false;  ///< register the fitted table (replaces the material for this process)
    std::string reference_wav; ///< optional: the dense reference render
    std::string fitted_wav;    ///< optional: the fitted table struck like the reference (round-trip check)
};

struct FitResponse {
    std::string material;
    u32 reference_modes = 0;
    u32 fitted_modes = 0;
    f64 reference_ms = 0.0;
    f64 fit_ms = 0.0;
    bool applied = false;
    std::string json;  ///< the fitted material preset (write to engine/audio_gen/presets/materials)
    std::string reference_wav;
    std::string fitted_wav;
};

} // namespace audio_gen_detail

void register_audio_gen_v2_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                                 std::function<std::filesystem::path()> scene_dir) {
    using namespace audio_gen_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "audio.modal_impact",
            .description = "Item 219 physically based modal impact (v2): a material's mode table (metal, glass, stone, wood, "
                           "concrete, casing, bell_bar; frequency ratio, loss-factor decay, gain) struck with a Hertz contact "
                           "(contact time from mass and speed low-passes the modes). impulse (N*s), speed (m/s), mass (kg) "
                           "and size (m) are continuous like a physics ContactImpact. bench_runs times the whole one-shot "
                           "synthesis. Returns the bank summary, timing, the WAV gate report of the normalised sound and the .wav.",
            .input_schema_json =
                R"({"type":"object","properties":{"material":{"type":"string","default":"metal"},"impulse":{"type":"number","default":5},"speed":{"type":"number","default":2},"mass":{"type":"number","default":0},"size":{"type":"number","default":0},"position":{"type":"number","default":0.31},"strength":{"type":"number","default":-1},"modes":{"type":"integer","minimum":0,"maximum":128,"default":0},"seed":{"type":"integer","minimum":0,"default":1},"output_path":{"type":"string"},"bench_runs":{"type":"integer","minimum":0,"maximum":10000,"default":0},"v21":{"type":"boolean","default":false}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ModalParams>(params_json, "audio.modal_impact");
            if (!p) return std::unexpected(p.error());
            const ag::ModalImpact im{.material = p->material, .impulse = p->impulse, .speed = p->speed, .mass = p->mass, .size = p->size,
                                     .position = p->position, .strength = p->strength, .modes = p->modes, .seed = p->seed, .v21 = p->v21};
            auto bank = ag::build_modal_bank(im, 48000.0f);
            if (!bank) return std::unexpected(bank.error());
            using clock = std::chrono::steady_clock;
            auto t0 = clock::now();
            auto pcm = ag::render_modal_impact(im, 48000);
            const f64 first_ms = std::chrono::duration<f64, std::milli>(clock::now() - t0).count();
            if (!pcm) return std::unexpected(pcm.error());
            ModalResponse r{.material = p->material, .modes = static_cast<u32>(bank->hz.size()), .seconds = bank->seconds,
                            .contact_ms = bank->contact_s * 1000.0f, .strength = bank->strength,
                            .lowest_hz = *std::ranges::min_element(bank->hz), .highest_hz = *std::ranges::max_element(bank->hz),
                            .avx2 = ag::modal_kernel_uses_avx2(), .render_ms = first_ms};
            if (p->bench_runs > 0) {
                std::vector<f64> t;
                t.reserve(p->bench_runs);
                for (u32 i = 0; i < p->bench_runs; ++i) {
                    t0 = clock::now();
                    auto again = ag::render_modal_impact(im, 48000);
                    t.push_back(std::chrono::duration<f64, std::milli>(clock::now() - t0).count());
                    if (!again) return std::unexpected(again.error());
                }
                std::ranges::sort(t);
                const auto q = [](const std::vector<f64>& v, f64 f) { return v[(std::min)(v.size() - 1, static_cast<usize>(f * static_cast<f64>(v.size())))]; };
                r.bench = {.runs = p->bench_runs, .p50_ms = q(t, 0.5), .p99_ms = q(t, 0.99), .max_ms = t.back(), .min_ms = t.front()};
                std::vector<f64> ev, blk;
                std::vector<f32> buf(512);
                for (u32 i = 0; i < p->bench_runs; ++i) {
                    t0 = clock::now();
                    auto voice = ag::ModalVoice::create(im, 48000);
                    if (!voice) return std::unexpected(voice.error());
                    u32 n = (*voice)->render(buf.data(), 512);
                    ev.push_back(std::chrono::duration<f64, std::milli>(clock::now() - t0).count());
                    while (n == 512) {
                        t0 = clock::now();
                        n = (*voice)->render(buf.data(), 512);
                        blk.push_back(std::chrono::duration<f64, std::milli>(clock::now() - t0).count());
                    }
                }
                std::ranges::sort(ev);
                std::ranges::sort(blk);
                r.bench.event_p50_ms = q(ev, 0.5);
                r.bench.event_p99_ms = q(ev, 0.99);
                if (!blk.empty()) {
                    r.bench.block512_p50_ms = q(blk, 0.5);
                    r.bench.block512_p99_ms = q(blk, 0.99);
                    r.bench.block512_max_ms = blk.back();
                }
            }
            audio::PcmSnapshot fin = *pcm;
            ag::finish_pcm(fin);
            r.gate = ag::verify_pcm(fin);
            auto wav = write_output(hooks, scene_dir(), p->output_path, fin);
            if (!wav) return std::unexpected(wav.error());
            r.wav = *wav;
            return to_json(r);
        });

    registry.register_tool(
        McpToolInfo{
            .name = "audio.modal_fit",
            .description = "Item 219 Analysis-by-Synthesis of a modal material preset: renders the material's dense physical "
                           "reference (shape formula with reference_modes modes, split degenerate pairs, mode-shape gains) and "
                           "fits a compact table of max_modes modes (FFT peaks + STFT decay lines). Returns the preset JSON "
                           "(write it under engine/audio_gen/presets/materials); apply registers it for this process. Only "
                           "own renders are analysed.",
            .input_schema_json =
                R"({"type":"object","properties":{"material":{"type":"string","default":"metal"},"reference_modes":{"type":"integer","minimum":8,"maximum":1024,"default":256},"max_modes":{"type":"integer","minimum":8,"maximum":128,"default":64},"seconds":{"type":"number","default":2},"apply":{"type":"boolean","default":false},"reference_wav":{"type":"string"},"fitted_wav":{"type":"string"}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<FitParams>(params_json, "audio.modal_fit");
            if (!p) return std::unexpected(p.error());
            const ag::ModalMaterial* m = ag::find_modal_material(p->material);
            if (m == nullptr) return make_error(ErrorCode::InvalidArgument, "Unknown modal material.", p->material);
            ag::ModalMaterial base = *m;
            base.table.clear(); // fit from the physical formula, not from an older fit
            using clock = std::chrono::steady_clock;
            auto t0 = clock::now();
            auto ref = ag::render_modal_reference(base, p->reference_modes, 48000, p->seconds);
            if (!ref) return std::unexpected(ref.error());
            FitResponse r{.material = p->material, .reference_modes = p->reference_modes,
                          .reference_ms = std::chrono::duration<f64, std::milli>(clock::now() - t0).count()};
            t0 = clock::now();
            auto fit = ag::fit_modal_material(base, *ref, p->max_modes);
            if (!fit) return std::unexpected(fit.error());
            r.fit_ms = std::chrono::duration<f64, std::milli>(clock::now() - t0).count();
            r.fitted_modes = static_cast<u32>(fit->table.size());
            r.json = ag::modal_material_to_json(*fit);
            if (!p->reference_wav.empty() || !p->fitted_wav.empty()) {
                // Same strike as the reference (2 m/s, reference mass, no contact noise) from the table.
                const f32 tau = base.contact_ms * 1e-3f * std::pow(2.0f, -0.2f);
                ag::ModalBank bank{.seconds = p->seconds, .contact_s = tau, .strength = 1.0f};
                f32 sum = 0.0f;
                for (const ag::ModalMode& t : fit->table) {
                    const f32 hz = base.base_hz * t.ratio, ft = hz * tau;
                    bank.hz.push_back(hz);
                    bank.decay.push_back(t.decay);
                    bank.amp.push_back(t.gain / (1.0f + ft * ft));
                    sum += bank.amp.back();
                }
                for (f32& a : bank.amp) a *= 2.0f / (std::max)(sum, 1e-6f);
                ag::ModalMaterial quiet = base;
                quiet.contact_noise = 0.0f;
                audio::PcmSnapshot fitted{.sample_rate = 48000, .channels = 1};
                ag::render_modal_bank(bank, quiet, 48000.0f, 1, fitted.samples, 0);
                auto rw = write_output(hooks, scene_dir(), p->reference_wav, *ref);
                if (!rw) return std::unexpected(rw.error());
                auto fw = write_output(hooks, scene_dir(), p->fitted_wav, fitted);
                if (!fw) return std::unexpected(fw.error());
                r.reference_wav = *rw;
                r.fitted_wav = *fw;
            }
            if (p->apply) {
                auto loaded = ag::load_sfx_v2_preset_json(r.json);
                if (!loaded) return std::unexpected(loaded.error());
                r.applied = true;
            }
            return to_json(r);
        });

}

} // namespace yr::ai_bridge
