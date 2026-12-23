// Item 175: Brown-Duda binaural node (kernel in hrtf_kernel.cpp) and the early reflection tap node.
#include "audio_nodes.hpp"

#include <algorithm>
#include <cmath>

namespace yr::audio {

namespace {

void hrtf_process(ma_node* node, const float** in, ma_uint32* in_count, float** out, ma_uint32* out_count) {
    auto* n = reinterpret_cast<HrtfNode*>(node);
    const u32 frames = (std::min)(*in_count, *out_count);
    *in_count = frames;
    *out_count = frames;
    const f32 azimuth = n->azimuth_rad.load(std::memory_order_relaxed), elevation = n->elevation_rad.load(std::memory_order_relaxed);
    IBinauralRenderer* ext = n->external != nullptr && frames == kMixBlock ? n->external->load(std::memory_order_acquire) : nullptr;
    if (ext != nullptr) {
        const f32 c = std::cos(elevation);
        ext->process(n->slot, n->used != ext, Vec3(c * std::sin(azimuth), std::sin(elevation), c * std::cos(azimuth)), in[0], out[0]);
    } else {
        n->kernel.process(in[0], out[0], frames, azimuth, elevation, n->rate);
    }
    n->used = ext;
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

ma_node* hrtf_base(HrtfNode& n) { return &n.base; }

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
