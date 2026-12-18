#pragma once

// Procedural DSP graph internals: a flat node list in topological order, evaluated block by
// block (kBlock frames) on mono buffers. Presets (procedural_presets.cpp) build these lists.

#include "yunreal/audio/procedural.hpp"

#include <array>
#include <vector>

namespace yr::audio::dsp {

inline constexpr u32 kBlock = 64;

enum class Op : u8 {
    Const,       // k0
    Param,       // drive slot k0 (smoothed, ramped per block)
    White,       // [-1, 1]
    Pink,        // Kellet economy pink
    Brown,       // leaky integrated white
    Sine,        // freq in0 (or k0) Hz
    SmoothNoise, // random walk targets at in0 (or k0) Hz, cosine interpolated, [-1, 1]
    Dust,        // random impulses at in0 (or k0) per second, amplitude [0.3, 1]
    Ping,        // resonator struck by in0 impulses, random freq [k0, k1] Hz, decay k2 s
    Lp,          // SVF low-pass: signal in0, cutoff in1 (or k0) Hz, resonance k1 (Q)
    Bp,          // SVF band-pass (unity peak)
    Hp,          // SVF high-pass
    Env,         // AR envelope on in0 > 0: attack k0 s, decay k1 s, amplitude jitter k2
    Trig,        // 1 on the first frame of a block after trigger()
    Mul,         // in0 * in1 (or k0)
    Add,         // in0 + in1 (+ in2)
    Map,         // in0 * k0 + k1
    Pow,         // max(in0, 0) ^ k0
    Tanh,        // tanh(in0 * k0)
    Clamp,       // clamp(in0, k0, k1)
};

struct NodeDesc {
    Op op = Op::Const;
    std::array<i16, 3> in{-1, -1, -1};
    std::array<f32, 4> k{};
};

struct GraphDesc {
    std::vector<NodeDesc> nodes;
    i16 out_l = -1;
    i16 out_r = -1; // -1: mono graph (out_l duplicated)
};

/// Node inputs; missing ones are -1 (a braced `{x}` means one input, never input 0).
struct In {
    i16 a = -1, b = -1, c = -1;
    In() = default;
    In(i16 x, i16 y = -1, i16 z = -1) : a(x), b(y), c(z) {}
};

/// Small builder used by the presets.
struct Builder {
    GraphDesc g;
    i16 add(Op op, In in = {}, std::array<f32, 4> k = {}) {
        g.nodes.push_back({op, {in.a, in.b, in.c}, k});
        return static_cast<i16>(g.nodes.size() - 1);
    }
    i16 c(f32 v) { return add(Op::Const, {}, {v}); }
    i16 param(u32 slot) { return add(Op::Param, {}, {static_cast<f32>(slot)}); }
    i16 mul(i16 a, i16 b) { return add(Op::Mul, In(a, b)); }
    i16 mulk(i16 a, f32 k) { return add(Op::Mul, In(a), {k}); }
    i16 sum(i16 a, i16 b, i16 c2 = -1) { return add(Op::Add, In(a, b, c2)); }
    i16 map(i16 a, f32 scale, f32 offset) { return add(Op::Map, In(a), {scale, offset}); }
    i16 pow(i16 a, f32 e) { return add(Op::Pow, In(a), {e}); }
    i16 filter(Op op, i16 sig, i16 cutoff, f32 q) { return add(op, In(sig, cutoff), {1000.0f, q}); }
    i16 filterk(Op op, i16 sig, f32 hz, f32 q) { return add(op, In(sig), {hz, q}); }
};

/// Builds the graph of a known preset (spec.preset already validated).
[[nodiscard]] GraphDesc build_preset(const ProceduralSpec& spec, bool stereo);

} // namespace yr::audio::dsp
