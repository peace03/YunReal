// Item 175: Brown-Duda binaural node and the early reflection tap node (see audio_nodes.hpp).
#include "audio_nodes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::audio {

namespace {

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr f32 kHeadRadius = 0.0875f; // m
constexpr f32 kSoundSpeed = 343.0f;
// Brown & Duda 1998, table 1 (delays in samples at 44.1 kHz).
constexpr std::array<f32, 5> kRho{0.5f, -1.0f, 0.5f, -0.25f, 0.25f};
constexpr std::array<f32, 5> kA{1.0f, 5.0f, 5.0f, 5.0f, 5.0f};
constexpr std::array<f32, 5> kB{2.0f, 4.0f, 7.0f, 11.0f, 13.0f};
constexpr std::array<f32, 5> kD{1.0f, 0.5f, 0.5f, 0.5f, 0.5f};
constexpr f32 kEarAngle = 100.0f * kPi / 180.0f; // ears slightly behind the head centre line

f32 read_frac(const std::array<f32, 64>& h, u32 pos, f32 delay) {
    const f32 d = std::clamp(delay, 0.0f, 62.0f);
    const u32 i = static_cast<u32>(d);
    const f32 f = d - static_cast<f32>(i);
    const f32 a = h[(pos - i) & 63u], b = h[(pos - i - 1) & 63u];
    return a + (b - a) * f;
}

void hrtf_process(ma_node* node, const float** in, ma_uint32* in_count, float** out, ma_uint32* out_count) {
    auto* n = reinterpret_cast<HrtfNode*>(node);
    const u32 frames = (std::min)(*in_count, *out_count);
    *in_count = frames;
    *out_count = frames;
    const f32 az = n->azimuth_rad.load(std::memory_order_relaxed);
    const f32 el = std::clamp(n->elevation_rad.load(std::memory_order_relaxed), -kPi * 0.5f, kPi * 0.5f);
    const Vec3 dir(std::sin(az) * std::cos(el), std::sin(el), std::cos(az) * std::cos(el));
    const f32 scale = n->rate / 44100.0f;

    // Targets for this block.
    std::array<f32, 5> tau{};
    const f32 el_deg = el * 180.0f / kPi;
    for (usize k = 0; k < 5; ++k) {
        tau[k] = (kA[k] * std::cos(az * 0.5f) * std::sin(kD[k] * (90.0f - el_deg) * kPi / 180.0f) + kB[k]) * scale;
    }
    std::array<f32, 2> itd{};
    std::array<f32, 2> b0{}, b1{}, a1{};
    const f32 beta = 2.0f * kSoundSpeed / kHeadRadius;
    const f32 kk = 2.0f * n->rate;
    for (int ear = 0; ear < 2; ++ear) {
        const f32 side = ear == 0 ? -1.0f : 1.0f;
        const Vec3 ear_dir(side * std::sin(kEarAngle), 0.0f, std::cos(kEarAngle));
        const f32 theta = std::acos(std::clamp(glm::dot(dir, ear_dir), -1.0f, 1.0f));
        const f32 t = theta < kPi * 0.5f ? 1.0f - std::cos(theta) : theta - kPi * 0.5f + 1.0f;
        itd[static_cast<usize>(ear)] = t * kHeadRadius / kSoundSpeed * n->rate;
        constexpr f32 kAlphaMin = 0.1f, kThetaMin = 150.0f * kPi / 180.0f;
        const f32 alpha = (1.0f + kAlphaMin * 0.5f) + (1.0f - kAlphaMin * 0.5f) * std::cos(theta / kThetaMin * kPi);
        const f32 a0 = kk + beta;
        b0[static_cast<usize>(ear)] = (alpha * kk + beta) / a0;
        b1[static_cast<usize>(ear)] = (beta - alpha * kk) / a0;
        a1[static_cast<usize>(ear)] = (beta - kk) / a0;
    }
    if (!n->primed) {
        n->tau = tau;
        n->itd = itd;
        n->primed = true;
    }
    const f32 inv = frames > 0 ? 1.0f / static_cast<f32>(frames) : 0.0f;
    const float* x = in[0];
    float* y = out[0];
    for (u32 i = 0; i < frames; ++i) {
        const f32 t = static_cast<f32>(i + 1) * inv;
        n->pos = (n->pos + 1) & 63u;
        n->hist[n->pos] = x[i];
        f32 p = x[i];
        for (usize k = 0; k < 5; ++k) p += kRho[k] * read_frac(n->hist, n->pos, n->tau[k] + (tau[k] - n->tau[k]) * t);
        n->pinna_hist[n->pos] = p;
        for (usize ear = 0; ear < 2; ++ear) {
            const f32 s = read_frac(n->pinna_hist, n->pos, n->itd[ear] + (itd[ear] - n->itd[ear]) * t);
            const f32 o = b0[ear] * s + b1[ear] * n->x1[ear] - a1[ear] * n->y1[ear];
            n->x1[ear] = s;
            n->y1[ear] = o;
            y[i * 2 + ear] = o;
        }
    }
    n->tau = tau;
    n->itd = itd;
}

ma_node_vtable g_hrtf_vtable = {hrtf_process, nullptr, 1, 1, 0};

void er_process(ma_node* node, const float** in, ma_uint32* in_count, float** out, ma_uint32* out_count) {
    auto* n = reinterpret_cast<EarlyReflectionNode*>(node);
    const u32 frames = *out_count;
    // Seqlock read: keep the previous taps if a write raced this block.
    EarlyReflectionNode::Taps next = n->current;
    const u32 s1 = n->seq.load(std::memory_order_acquire);
    if ((s1 & 1u) == 0) {
        EarlyReflectionNode::Taps copy = n->shared;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (n->seq.load(std::memory_order_relaxed) == s1) next = copy;
    }
    const EarlyReflectionNode::Taps prev = n->current;
    const u32 taps = (std::max)(prev.count, next.count);
    const f32 inv = frames > 0 ? 1.0f / static_cast<f32>(frames) : 0.0f;
    const float* x = (in != nullptr && in[0] != nullptr) ? in[0] : nullptr;
    float* y = out[0];
    constexpr u32 kMask = EarlyReflectionNode::kMaxDelay - 1;
    for (u32 i = 0; i < frames; ++i) {
        const f32 mono = x != nullptr ? 0.5f * (x[i * 2] + x[i * 2 + 1]) : 0.0f;
        n->lp += 0.35f * (mono - n->lp); // ~4 kHz wall absorption
        n->pos = (n->pos + 1) & kMask;
        n->line[n->pos] = n->lp;
        const f32 t = static_cast<f32>(i + 1) * inv;
        f32 l = 0.0f, r = 0.0f;
        for (u32 k = 0; k < taps; ++k) {
            const f32 d0 = k < prev.count ? prev.delay[k] : next.delay[k];
            const f32 d1 = k < next.count ? next.delay[k] : prev.delay[k];
            const f32 gl = (k < prev.count ? prev.gain_l[k] : 0.0f) * (1.0f - t) + (k < next.count ? next.gain_l[k] : 0.0f) * t;
            const f32 gr = (k < prev.count ? prev.gain_r[k] : 0.0f) * (1.0f - t) + (k < next.count ? next.gain_r[k] : 0.0f) * t;
            const f32 d = std::clamp(d0 + (d1 - d0) * t, 1.0f, static_cast<f32>(EarlyReflectionNode::kMaxDelay - 2));
            const u32 di = static_cast<u32>(d);
            const f32 fr = d - static_cast<f32>(di);
            const f32 a = n->line[(n->pos - di) & kMask], b = n->line[(n->pos - di - 1) & kMask];
            const f32 v = a + (b - a) * fr;
            l += v * gl;
            r += v * gr;
        }
        y[i * 2] = l;
        y[i * 2 + 1] = r;
    }
    n->current = next;
    if (in_count != nullptr) *in_count = frames;
}

ma_node_vtable g_er_vtable = {er_process, nullptr, 1, 1,
                              MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

} // namespace

ma_result hrtf_node_init(ma_node_graph* graph, u32 sample_rate, HrtfNode* node) {
    static const ma_uint32 kIn = 1, kOut = 2;
    ma_node_config cfg = ma_node_config_init();
    cfg.vtable = &g_hrtf_vtable;
    cfg.pInputChannels = &kIn;
    cfg.pOutputChannels = &kOut;
    node->rate = static_cast<f32>(sample_rate);
    return ma_node_init(graph, &cfg, nullptr, &node->base);
}

void hrtf_node_uninit(HrtfNode* node) {
    ma_node_uninit(&node->base, nullptr);
}

void hrtf_node_set_direction(HrtfNode* node, const Vec3& d) {
    const f32 len = glm::length(d);
    if (!(len > 1e-6f) || !std::isfinite(len)) return;
    const Vec3 u = d / len;
    node->azimuth_rad.store(std::atan2(u.x, u.z), std::memory_order_relaxed);
    node->elevation_rad.store(std::asin(std::clamp(u.y, -1.0f, 1.0f)), std::memory_order_relaxed);
}

ma_result er_node_init(ma_node_graph* graph, EarlyReflectionNode* node) {
    static const ma_uint32 kCh = 2;
    ma_node_config cfg = ma_node_config_init();
    cfg.vtable = &g_er_vtable;
    cfg.pInputChannels = &kCh;
    cfg.pOutputChannels = &kCh;
    return ma_node_init(graph, &cfg, nullptr, &node->base);
}

void er_node_uninit(EarlyReflectionNode* node) {
    ma_node_uninit(&node->base, nullptr);
}

void er_node_set_taps(EarlyReflectionNode* node, const EarlyReflectionNode::Taps& taps) {
    node->seq.fetch_add(1, std::memory_order_acq_rel); // odd: writing
    node->shared = taps;
    node->seq.fetch_add(1, std::memory_order_release);
}

} // namespace yr::audio
