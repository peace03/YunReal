// Item 221 (Phase F2-a): forced alignment (class-template Viterbi) + dominance coarticulation.

#include "yunreal/facial/viseme.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>

namespace yr::facial {

namespace {

constexpr f32 kHop = 0.01f;   // 100 Hz features
constexpr f32 kWin = 0.025f;

struct Frame {
    f32 e = 0.0f;  ///< normalised log energy 0..1
    f32 z = 0.0f;  ///< zero-crossing rate (crossings per sample, x2 -> 0..1)
    f32 v = 0.0f;  ///< voicing (normalised autocorrelation peak 80..400 Hz)
};

std::vector<Frame> features(std::span<const f32> pcm, u32 sr) {
    const usize hop = std::max<usize>(1, static_cast<usize>(kHop * static_cast<f32>(sr)));
    const usize win = static_cast<usize>(kWin * static_cast<f32>(sr));
    const usize count = pcm.size() / hop + 1;
    std::vector<Frame> f(count);
    std::vector<f32> db(count);
    const usize lag_min = sr / 400, lag_max = sr / 80;
    for (usize k = 0; k < count; ++k) {
        const usize a = k * hop;
        const usize b = std::min(pcm.size(), a + win);
        f64 sum = 0.0;
        u32 zc = 0;
        for (usize i = a; i < b; ++i) {
            sum += static_cast<f64>(pcm[i]) * pcm[i];
            if (i > a && (pcm[i] >= 0.0f) != (pcm[i - 1] >= 0.0f)) ++zc;
        }
        const usize len = b > a ? b - a : 1;
        db[k] = 10.0f * std::log10(static_cast<f32>(sum / static_cast<f64>(len)) + 1e-10f);
        f[k].z = std::min(1.0f, 2.0f * static_cast<f32>(zc) / static_cast<f32>(len));
        // voicing: best normalised autocorrelation in the pitch range (every 2nd lag, enough for a class cue)
        if (b - a > lag_max + 8 && sum > 1e-8) {
            f32 best = 0.0f;
            for (usize lag = lag_min; lag <= lag_max; lag += 2) {
                f64 num = 0.0, e0 = 0.0, e1 = 0.0;
                for (usize i = a; i + lag < b; ++i) {
                    num += static_cast<f64>(pcm[i]) * pcm[i + lag];
                    e0 += static_cast<f64>(pcm[i]) * pcm[i];
                    e1 += static_cast<f64>(pcm[i + lag]) * pcm[i + lag];
                }
                best = std::max(best, static_cast<f32>(num / std::sqrt(e0 * e1 + 1e-12)));
            }
            f[k].v = std::clamp(best, 0.0f, 1.0f);
        }
    }
    std::vector<f32> sorted = db;
    std::ranges::sort(sorted);
    const f32 floor = sorted[sorted.size() / 10];
    const f32 peak = sorted[std::min(sorted.size() - 1, sorted.size() * 98 / 100)];
    for (usize k = 0; k < count; ++k) f[k].e = std::clamp((db[k] - floor) / std::max(1.0f, peak - floor), 0.0f, 1.0f);
    return f;
}

struct Template {
    f32 e, v, z;
    f32 dur;  ///< expected frames (geometric duration prior)
};

Template template_of(std::string_view sym, std::string_view vis) {
    if (sym == "_" || sym == "|") return {0.05f, 0.0f, 0.3f, sym == "|" ? 18.0f : 6.0f};
    if (vis == "aa" || vis == "E" || vis == "I" || vis == "O" || vis == "U" || vis == "@") return {0.85f, 0.8f, 0.1f, 8.0f};
    if (sym == "m" || sym == "n" || sym == "ŋ" || sym == "l" || sym == "ɹ" || sym == "w" || sym == "j" || sym == "ɚ") return {0.6f, 0.7f, 0.1f, 6.0f};
    if (sym == "v" || sym == "ð" || sym == "z" || sym == "ʒ" || sym == "ʤ") return {0.45f, 0.5f, 0.35f, 6.0f};
    if (sym == "s" || sym == "ʃ" || sym == "ʧ") return {0.4f, 0.1f, 0.7f, 9.0f};
    if (sym == "f" || sym == "θ" || sym == "h") return {0.25f, 0.1f, 0.45f, 7.0f};
    return {0.3f, 0.25f, 0.3f, 5.0f}; // stops, flap
}

f32 emission(const Frame& f, const Template& t) {
    const f32 de = (f.e - t.e) / 0.25f, dv = (f.v - t.v) / 0.35f, dz = (f.z - t.z) / 0.35f;
    return de * de + 0.7f * dv * dv + 0.5f * dz * dz;
}

f32 dominance_of(std::string_view vis) {
    if (vis == "PP") return 3.0f;
    if (vis == "FF") return 2.2f;
    if (vis == "U" || vis == "O" || vis == "CH") return 1.4f;
    if (vis == "aa" || vis == "E" || vis == "I" || vis == "@") return 1.0f;
    if (vis == "sil") return 0.8f;
    return 0.6f;
}

struct Alignment {
    std::vector<PhonemeSpan> spans;
    std::vector<Frame> frames;
    u32 phonemes = 0;
    u32 pauses = 0;
};

Result<Alignment> align(std::string_view phonemes, std::span<const f32> pcm, u32 sample_rate) {
    if (sample_rate < 8000 || pcm.empty()) return make_error(ErrorCode::InvalidArgument, "Viseme bake needs PCM at >= 8 kHz.");
    std::vector<std::string> syms = split_phonemes(phonemes);
    if (syms.empty()) return make_error(ErrorCode::InvalidArgument, "No phonemes to align.");
    // States: leading pause (skippable), phonemes, boundaries ("_" skippable, "|" required), trailing pause.
    struct State {
        std::string sym;
        std::string vis;
        Template t;
        bool skippable = false;
    };
    std::vector<State> st;
    st.push_back({"_", "sil", template_of("_", "sil"), true});
    for (const std::string& s : syms) {
        const std::string vis = (s == "_" || s == "|") ? std::string("sil") : std::string(viseme_of(s));
        st.push_back({s, vis, template_of(s, vis), s == "_"});
    }
    st.push_back({"_", "sil", template_of("_", "sil"), true});
    std::vector<Frame> fr = features(pcm, sample_rate);
    const usize T = fr.size(), S = st.size();
    if (T < S / 2) return make_error(ErrorCode::InvalidArgument, "Audio too short for the phoneme sequence.");

    // Viterbi (log costs). stay = -log(1 - 1/d), move = -log(1/d); skip a skippable next state.
    constexpr f32 kInf = std::numeric_limits<f32>::infinity();
    std::vector<f32> cost(S, kInf), next(S);
    std::vector<u32> back(T * S, 0);
    cost[0] = emission(fr[0], st[0].t);
    cost[1] = emission(fr[0], st[1].t);
    for (usize t = 1; t < T; ++t) {
        for (usize s = 0; s < S; ++s) {
            const f32 d = std::max(1.5f, st[s].t.dur);
            f32 best = cost[s] - std::log(1.0f - 1.0f / d);
            u32 arg = static_cast<u32>(s);
            if (s >= 1) {
                const f32 dp = std::max(1.5f, st[s - 1].t.dur);
                const f32 c = cost[s - 1] - std::log(1.0f / dp);
                if (c < best) best = c, arg = static_cast<u32>(s - 1);
            }
            if (s >= 2 && st[s - 1].skippable) {
                const f32 dp = std::max(1.5f, st[s - 2].t.dur);
                const f32 c = cost[s - 2] - std::log(1.0f / dp) + 1.0f;
                if (c < best) best = c, arg = static_cast<u32>(s - 2);
            }
            next[s] = best + emission(fr[t], st[s].t);
            back[t * S + s] = arg;
        }
        std::swap(cost, next);
    }
    usize s_end = cost[S - 1] <= cost[S - 2] ? S - 1 : S - 2;
    std::vector<u32> path(T);
    for (usize t = T; t-- > 0;) {
        path[t] = static_cast<u32>(s_end);
        if (t > 0) s_end = back[t * S + s_end];
    }

    Alignment out;
    out.phonemes = static_cast<u32>(std::ranges::count_if(syms, [](const std::string& s) { return s != "_" && s != "|"; }));
    for (usize t = 0; t < T;) {
        usize e = t;
        while (e + 1 < T && path[e + 1] == path[t]) ++e;
        const State& s = st[path[t]];
        out.spans.push_back({s.sym, s.vis, static_cast<f32>(t) * kHop, static_cast<f32>(e + 1) * kHop});
        if (s.vis == "sil" && (e + 1 - t) >= 6) ++out.pauses;
        t = e + 1;
    }
    out.frames = std::move(fr);
    return out;
}

} // namespace

Result<std::vector<PhonemeSpan>> align_phonemes(std::string_view phonemes, std::span<const f32> pcm, u32 sample_rate) {
    auto a = align(phonemes, pcm, sample_rate);
    if (!a) return std::unexpected(a.error());
    return std::move(a->spans);
}

Result<FacialClip> bake_viseme_clip(std::string_view phonemes, std::span<const f32> pcm, u32 sample_rate, const VisemeBakeParams& params,
                                    VisemeBakeReport* report) {
    const auto t0 = std::chrono::steady_clock::now();
    if (!(params.fps > 0.0f) || params.fps > 240.0f) return make_error(ErrorCode::InvalidArgument, "Viseme bake fps must be in (0, 240].");
    auto aligned = align(phonemes, pcm, sample_rate);
    if (!aligned) return std::unexpected(aligned.error());
    const auto t_align = std::chrono::steady_clock::now();
    std::vector<PhonemeSpan>& spans = aligned->spans;
    const std::vector<Frame>& fr = aligned->frames;
    const usize T = fr.size();
    // Energy envelope (smoothed) for the jaw.
    std::vector<f32> env(T);
    f32 acc = 0.0f;
    for (usize t = 0; t < T; ++t) env[t] = acc = acc + (fr[t].e - acc) * 0.5f;

    const f32 duration = static_cast<f32>(pcm.size()) / static_cast<f32>(sample_rate);
    const usize frames = static_cast<usize>(std::floor(duration * params.fps)) + 1;
    std::vector<ArkitWeights> out(frames);
    std::vector<ArkitWeights> poses(spans.size());
    std::vector<f32> alpha(spans.size());
    for (usize i = 0; i < spans.size(); ++i) {
        poses[i] = viseme_pose(spans[i].viseme);
        alpha[i] = dominance_of(spans[i].viseme);
    }
    const ArkitWeights emo = emotion_pose(params.emotion);
    for (usize k = 0; k < frames; ++k) {
        const f32 t = static_cast<f32>(k) / params.fps + params.lead_s;
        ArkitWeights w{};
        f32 dsum = 0.0f, dpp = 0.0f;
        for (usize i = 0; i < spans.size(); ++i) {
            const f32 c = 0.5f * (spans[i].start_s + spans[i].end_s);
            const f32 half = 0.3f * (spans[i].end_s - spans[i].start_s);
            const f32 dist = std::max(0.0f, std::abs(t - c) - half);
            if (dist > 0.4f) continue;
            const f32 dm = alpha[i] * std::exp(-params.dominance_rate * dist);
            dsum += dm;
            if (spans[i].viseme == "PP") dpp += dm;
            for (u32 ch = 0; ch < kArkitCount; ++ch) w[ch] += dm * poses[i][ch];
        }
        if (dsum > 0.0f) {
            for (f32& x : w) x /= dsum;
        }
        const usize ti = std::min(T - 1, static_cast<usize>(std::max(0.0f, t) / kHop));
        const f32 jaw_gain = (1.0f - params.energy_jaw) + params.energy_jaw * std::min(1.3f, 1.3f * env[ti]);
        w[arkit::jawOpen] *= params.jaw_scale * jaw_gain;
        // Bilabial closure: close the lips over whatever jaw is left (ARKit mouthClose semantics).
        const f32 closure = dsum > 0.0f ? dpp / dsum : 0.0f;
        w[arkit::mouthClose] = std::max(w[arkit::mouthClose], w[arkit::jawOpen] * std::min(1.0f, closure * 1.4f));
        if (params.emotion_strength > 0.0f) {
            for (u32 ch = 0; ch < kArkitCount; ++ch) w[ch] += params.emotion_strength * emo[ch];
        }
        for (f32& x : w) x = std::clamp(x, 0.0f, 1.0f);
        out[k] = w;
    }
    FacialClip clip = clip_from_frames(out, params.fps, params.tolerance);
    clip.source = "viseme-fallback";
    clip.interp = "linear";
    if (params.emotion_strength > 0.0f) clip.emotions.push_back({0.0f, params.emotion, params.emotion_strength});
    if (report) {
        report->phonemes = aligned->phonemes;
        report->frames_100hz = static_cast<u32>(T);
        report->pauses = aligned->pauses;
        report->align_ms = std::chrono::duration<f64, std::milli>(t_align - t0).count();
        report->bake_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        report->spans = std::move(spans);
    }
    return clip;
}

} // namespace yr::facial
