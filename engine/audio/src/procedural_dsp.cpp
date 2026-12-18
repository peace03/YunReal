// Item 175: procedural DSP graph runtime (block-based, allocation-free while rendering).
// Clip id parsing, offline render, WAV writer and analysis: procedural_offline.cpp.
#include "procedural_internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

namespace yr::audio {

namespace {

constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;

struct NodeState {
    f32 a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f, e = 0.0f, f = 0.0f;
    u32 rng = 1;
    int stage = 0;
};

f32 rand01(u32& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<f32>(s >> 8) * (1.0f / 16777216.0f);
}

} // namespace

struct ProceduralGraph::Impl {
    ProceduralSpec spec;
    dsp::GraphDesc desc;
    f32 rate = 48000.0f;
    std::vector<std::array<f32, dsp::kBlock>> buf;
    std::vector<NodeState> state;
    std::vector<u8> control; // 1: evaluated once per block (parameters, LFOs and their math)
    std::array<std::atomic<f32>, kProceduralSlots> drive{};
    std::array<f32, kProceduralSlots> smoothed{};
    std::array<f32, kProceduralSlots> previous{};
    bool primed = false;
    std::atomic<u32> triggers{0};
    u32 seen_triggers = 0;
    u32 block_pos = dsp::kBlock; // consumed frames of the current block

    f32 input(const dsp::NodeDesc& n, int slot, u32 i, f32 fallback) const {
        return n.in[static_cast<usize>(slot)] >= 0 ? buf[static_cast<usize>(n.in[static_cast<usize>(slot)])][i] : fallback;
    }

    /// Block-rate value of a control node (inputs are control nodes too: their [0] is the value).
    f32 control_value(const dsp::NodeDesc& n, NodeState& st) {
        const f32 x = input(n, 0, 0, 0.0f);
        switch (n.op) {
        case dsp::Op::Const: return n.k[0];
        case dsp::Op::Param: return smoothed[(std::min)(static_cast<u32>(n.k[0]), kProceduralSlots - 1)];
        case dsp::Op::SmoothNoise:
            st.a += (std::max)(input(n, 0, 0, n.k[0]), 0.0f) * static_cast<f32>(dsp::kBlock) / rate;
            if (st.a >= 1.0f) {
                st.a -= std::floor(st.a);
                st.b = st.c;
                st.c = rand01(st.rng) * 2.0f - 1.0f;
            }
            return st.b + (st.c - st.b) * 0.5f * (1.0f - std::cos(std::numbers::pi_v<f32> * st.a));
        case dsp::Op::Mul: return x * input(n, 1, 0, n.k[0]);
        case dsp::Op::Add: return x + input(n, 1, 0, 0.0f) + input(n, 2, 0, 0.0f);
        case dsp::Op::Map: return x * n.k[0] + n.k[1];
        case dsp::Op::Pow: return std::pow((std::max)(x, 0.0f), n.k[0]);
        case dsp::Op::Tanh: return std::tanh(x * n.k[0]);
        case dsp::Op::Clamp: return std::clamp(x, n.k[0], n.k[1]);
        default: return 0.0f;
        }
    }

    void classify() {
        control.assign(desc.nodes.size(), 0);
        for (usize i = 0; i < desc.nodes.size(); ++i) {
            const dsp::NodeDesc& n = desc.nodes[i];
            bool inputs_ctrl = true;
            for (const i16 in : n.in) {
                if (in >= 0 && control[static_cast<usize>(in)] == 0) inputs_ctrl = false;
            }
            switch (n.op) {
            case dsp::Op::Const:
            case dsp::Op::Param: control[i] = 1; break;
            case dsp::Op::SmoothNoise:
            case dsp::Op::Mul:
            case dsp::Op::Add:
            case dsp::Op::Map:
            case dsp::Op::Pow:
            case dsp::Op::Tanh:
            case dsp::Op::Clamp: control[i] = inputs_ctrl ? 1 : 0; break;
            default: break;
            }
        }
    }

    void process_block() {
        // Parameters: one-pole toward the target (~50 ms), linear ramp inside the block.
        const f32 alpha = 1.0f - std::exp(-static_cast<f32>(dsp::kBlock) / (0.05f * rate));
        for (u32 s = 0; s < kProceduralSlots; ++s) {
            const f32 target = spec.fixed[s] ? spec.values[s] : drive[s].load(std::memory_order_relaxed);
            previous[s] = primed ? smoothed[s] : target;
            smoothed[s] = primed ? smoothed[s] + (target - smoothed[s]) * alpha : target;
        }
        primed = true;
        const u32 trig_now = triggers.load(std::memory_order_relaxed);
        const bool fired = trig_now != seen_triggers;
        seen_triggers = trig_now;

        for (usize ni = 0; ni < desc.nodes.size(); ++ni) {
            const dsp::NodeDesc& n = desc.nodes[ni];
            NodeState& st = state[ni];
            auto& out = buf[ni];
            if (control[ni] != 0) {
                out.fill(control_value(n, st));
                continue;
            }
            switch (n.op) {
            case dsp::Op::Const:
                out.fill(n.k[0]);
                break;
            case dsp::Op::Param: {
                const u32 s = (std::min)(static_cast<u32>(n.k[0]), kProceduralSlots - 1);
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    out[i] = previous[s] + (smoothed[s] - previous[s]) * (static_cast<f32>(i + 1) / dsp::kBlock);
                }
                break;
            }
            case dsp::Op::White:
                for (f32& o : out) o = rand01(st.rng) * 2.0f - 1.0f;
                break;
            case dsp::Op::Pink:
                for (f32& o : out) {
                    const f32 w = rand01(st.rng) * 2.0f - 1.0f;
                    st.a = 0.99765f * st.a + w * 0.0990460f;
                    st.b = 0.96300f * st.b + w * 0.2965164f;
                    st.c = 0.57000f * st.c + w * 1.0526913f;
                    o = (st.a + st.b + st.c + w * 0.1848f) * 0.12f;
                }
                break;
            case dsp::Op::Brown:
                for (f32& o : out) {
                    st.a = 0.998f * st.a + 0.02f * (rand01(st.rng) * 2.0f - 1.0f);
                    o = st.a * 3.0f;
                }
                break;
            case dsp::Op::Sine:
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    st.a += input(n, 0, i, n.k[0]) / rate;
                    st.a -= std::floor(st.a);
                    out[i] = std::sin(kTwoPi * st.a);
                }
                break;
            case dsp::Op::SmoothNoise:
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    st.a += (std::max)(input(n, 0, i, n.k[0]), 0.0f) / rate;
                    if (st.a >= 1.0f) {
                        st.a -= std::floor(st.a);
                        st.b = st.c;
                        st.c = rand01(st.rng) * 2.0f - 1.0f;
                    }
                    out[i] = st.b + (st.c - st.b) * 0.5f * (1.0f - std::cos(std::numbers::pi_v<f32> * st.a));
                }
                break;
            case dsp::Op::Dust:
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    const f32 p = (std::max)(input(n, 0, i, n.k[0]), 0.0f) / rate;
                    out[i] = rand01(st.rng) < p ? 0.3f + 0.7f * rand01(st.rng) : 0.0f;
                }
                break;
            case dsp::Op::Ping:
                // st.a/b: y1/y2, st.c: 2 r cos w, st.d: r^2, st.e: sin w
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    const f32 x = input(n, 0, i, 0.0f);
                    if (x > 0.0f) {
                        const f32 hz = n.k[0] + (n.k[1] - n.k[0]) * rand01(st.rng);
                        const f32 w = kTwoPi * std::clamp(hz, 20.0f, 0.45f * rate) / rate;
                        const f32 r = std::exp(-6.9f / ((std::max)(n.k[2], 1e-3f) * rate));
                        st.c = 2.0f * r * std::cos(w);
                        st.d = r * r;
                        st.e = std::sin(w);
                    }
                    const f32 y = st.c * st.a - st.d * st.b + x * st.e;
                    st.b = st.a;
                    st.a = y;
                    out[i] = y;
                }
                break;
            case dsp::Op::Lp:
            case dsp::Op::Bp:
            case dsp::Op::Hp: {
                // TPT state-variable filter (Zavalishin), coefficients per block. st.a/b: ic1/ic2.
                const f32 fc = std::clamp(input(n, 1, 0, n.k[0]), 20.0f, 0.45f * rate);
                const f32 g = std::tan(std::numbers::pi_v<f32> * fc / rate);
                const f32 k = 1.0f / (std::max)(n.k[1], 0.05f);
                const f32 a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    const f32 v0 = input(n, 0, i, 0.0f);
                    const f32 v3 = v0 - st.b;
                    const f32 v1 = a1 * st.a + a2 * v3;
                    const f32 v2 = st.b + a2 * st.a + a3 * v3;
                    st.a = 2.0f * v1 - st.a;
                    st.b = 2.0f * v2 - st.b;
                    out[i] = n.op == dsp::Op::Lp ? v2 : (n.op == dsp::Op::Bp ? v1 * k : v0 - k * v1 - v2);
                }
                break;
            }
            case dsp::Op::Env: {
                // st.a: value, st.b: peak, stage 1 attack / 2 decay
                const f32 attack_frames = (std::max)(n.k[0], 1e-4f) * rate;
                const f32 decay_mul = std::exp(-6.9f / ((std::max)(n.k[1], 1e-3f) * rate));
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    if (input(n, 0, i, 0.0f) > 0.0f) {
                        st.stage = 1;
                        st.b = (std::max)(0.0f, 1.0f + n.k[2] * (rand01(st.rng) * 2.0f - 1.0f));
                    }
                    if (st.stage == 1) {
                        st.a += st.b / attack_frames;
                        if (st.a >= st.b) {
                            st.a = st.b;
                            st.stage = 2;
                        }
                    } else if (st.stage == 2) {
                        st.a *= decay_mul;
                    }
                    out[i] = st.a;
                }
                break;
            }
            case dsp::Op::Trig:
                out.fill(0.0f);
                out[0] = fired ? 1.0f : 0.0f;
                break;
            case dsp::Op::Mul:
                for (u32 i = 0; i < dsp::kBlock; ++i) out[i] = input(n, 0, i, 0.0f) * input(n, 1, i, n.k[0]);
                break;
            case dsp::Op::Add:
                for (u32 i = 0; i < dsp::kBlock; ++i) {
                    out[i] = input(n, 0, i, 0.0f) + input(n, 1, i, 0.0f) + input(n, 2, i, 0.0f);
                }
                break;
            case dsp::Op::Map:
                for (u32 i = 0; i < dsp::kBlock; ++i) out[i] = input(n, 0, i, 0.0f) * n.k[0] + n.k[1];
                break;
            case dsp::Op::Pow:
                for (u32 i = 0; i < dsp::kBlock; ++i) out[i] = std::pow((std::max)(input(n, 0, i, 0.0f), 0.0f), n.k[0]);
                break;
            case dsp::Op::Tanh:
                for (u32 i = 0; i < dsp::kBlock; ++i) out[i] = std::tanh(input(n, 0, i, 0.0f) * n.k[0]);
                break;
            case dsp::Op::Clamp:
                for (u32 i = 0; i < dsp::kBlock; ++i) out[i] = std::clamp(input(n, 0, i, 0.0f), n.k[0], n.k[1]);
                break;
            }
        }
    }
};

ProceduralGraph::ProceduralGraph() : impl_(std::make_unique<Impl>()) {}
ProceduralGraph::~ProceduralGraph() = default;

Result<std::unique_ptr<ProceduralGraph>> ProceduralGraph::create(const ProceduralSpec& spec, u32 sample_rate,
                                                                 u32 channels) {
    if (find_procedural_preset(spec.preset) == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "Unknown procedural preset.", spec.preset);
    }
    if (sample_rate < 8000) {
        return make_error(ErrorCode::InvalidArgument, "Procedural sample rate must be >= 8000.");
    }
    auto g = std::make_unique<ProceduralGraph>();
    Impl& m = *g->impl_;
    m.spec = spec;
    m.rate = static_cast<f32>(sample_rate);
    m.desc = dsp::build_preset(spec, channels >= 2);
    m.buf.assign(m.desc.nodes.size(), {});
    m.state.assign(m.desc.nodes.size(), {});
    m.classify();
    for (usize i = 0; i < m.state.size(); ++i) {
        u64 x = (spec.seed + 1) * 0x9E3779B97F4A7C15ull + (i + 1) * 0xBF58476D1CE4E5B9ull;
        x ^= x >> 31;
        m.state[i].rng = static_cast<u32>(x) | 1u;
        m.state[i].c = rand01(m.state[i].rng) * 2.0f - 1.0f; // SmoothNoise first target
    }
    for (u32 s = 0; s < kProceduralSlots; ++s) m.drive[s].store(spec.values[s]);
    return g;
}

void ProceduralGraph::set_drive(u32 slot, f32 value) {
    if (slot < kProceduralSlots && std::isfinite(value)) impl_->drive[slot].store(value, std::memory_order_relaxed);
}

void ProceduralGraph::trigger() {
    impl_->triggers.fetch_add(1, std::memory_order_relaxed);
}

void ProceduralGraph::render(f32* out, u32 frames, u32 channels) {
    Impl& m = *impl_;
    const i16 ol = m.desc.out_l, orr = m.desc.out_r >= 0 ? m.desc.out_r : m.desc.out_l;
    const f32 gain = m.spec.gain;
    for (u32 f = 0; f < frames; ++f) {
        if (m.block_pos >= dsp::kBlock) {
            m.process_block();
            m.block_pos = 0;
        }
        const f32 l = std::clamp(m.buf[static_cast<usize>(ol)][m.block_pos] * gain, -1.0f, 1.0f);
        const f32 r = std::clamp(m.buf[static_cast<usize>(orr)][m.block_pos] * gain, -1.0f, 1.0f);
        ++m.block_pos;
        f32* frame = out + static_cast<usize>(f) * channels;
        if (channels == 1) {
            frame[0] = m.desc.out_r >= 0 ? 0.5f * (l + r) : l;
            continue;
        }
        for (u32 c = 0; c < channels; ++c) frame[c] = (c % 2 == 0) ? l : r;
    }
}

u32 ProceduralGraph::node_count() const noexcept {
    return static_cast<u32>(impl_->desc.nodes.size());
}

const ProceduralSpec& ProceduralGraph::spec() const noexcept {
    return impl_->spec;
}

} // namespace yr::audio
