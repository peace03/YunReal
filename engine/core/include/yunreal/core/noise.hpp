#pragma once

// Item 211 (Phase E1): shared coherent noise over FastNoise Lite v1.1.1 (MIT, Jordan Peck and
// contributors; THIRD_PARTY_LICENSES.md). New features only: terrain_gen, foliage wind and grass
// keep their own noise so existing output stays bit identical. The GPU mirror is
// shaders/third_party/FastNoiseLite.hlsl (same commit) driven by yr::render::GpuNoiseField.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <memory>
#include <span>
#include <string_view>

namespace yr::noise {

/// Values match FastNoise Lite's NoiseType / FNL_NOISE_* (the GPU constant buffer passes them as is).
enum class NoiseType : i32 { OpenSimplex2 = 0, OpenSimplex2S, Cellular, Perlin, ValueCubic, Value };
/// FastNoise Lite FractalType None / FBm / Ridged / PingPong (domain-warp fractals are not exposed).
enum class FractalType : i32 { None = 0, FBm, Ridged, PingPong };
enum class CellularDistance : i32 { Euclidean = 0, EuclideanSq, Manhattan, Hybrid };
enum class CellularReturn : i32 { CellValue = 0, Distance, Distance2, Distance2Add, Distance2Sub, Distance2Mul, Distance2Div };

/// Every FastNoise Lite parameter the wrapper exposes; defaults = FastNoise Lite defaults except
/// octaves (3, the shared FBm setting) and fractal (None).
struct NoiseDesc {
    i32 seed = 1337;
    f32 frequency = 0.01f;
    NoiseType type = NoiseType::OpenSimplex2;
    FractalType fractal = FractalType::None;
    i32 octaves = 3;
    f32 lacunarity = 2.0f;
    f32 gain = 0.5f;
    f32 weighted_strength = 0.0f;
    f32 ping_pong_strength = 2.0f;
    CellularDistance cellular_distance = CellularDistance::EuclideanSq;
    CellularReturn cellular_return = CellularReturn::Distance;
    f32 cellular_jitter = 1.0f;
};

/// Range / finite checks (octaves 1..16, frequency > 0, ...).
[[nodiscard]] Result<void> validate(const NoiseDesc& desc);

/// Name <-> enum for tools and JSON ("opensimplex2", "fbm", "euclidean_sq", "distance2_add", ...).
[[nodiscard]] Result<NoiseType> parse_noise_type(std::string_view name);
[[nodiscard]] Result<FractalType> parse_fractal_type(std::string_view name);
[[nodiscard]] Result<CellularDistance> parse_cellular_distance(std::string_view name);
[[nodiscard]] Result<CellularReturn> parse_cellular_return(std::string_view name);

/// One configured generator. Sampling is const and thread safe; about 100 bytes, cheap to copy.
class NoiseSampler {
public:
    explicit NoiseSampler(const NoiseDesc& desc = {});
    ~NoiseSampler();
    NoiseSampler(const NoiseSampler& other);
    NoiseSampler& operator=(const NoiseSampler& other);
    NoiseSampler(NoiseSampler&&) noexcept;
    NoiseSampler& operator=(NoiseSampler&&) noexcept;

    /// Roughly -1..1 (fractals are normalised by FastNoise Lite's bounding).
    [[nodiscard]] f32 sample(f32 x, f32 y) const noexcept;
    [[nodiscard]] f32 sample(f32 x, f32 y, f32 z) const noexcept;
    [[nodiscard]] const NoiseDesc& desc() const noexcept { return desc_; }

private:
    struct Impl;
    NoiseDesc desc_;
    std::unique_ptr<Impl> impl_;
};

struct NoiseGrid {
    u32 width = 0;
    u32 height = 0;
    std::array<f32, 2> origin{0.0f, 0.0f}; ///< sample (0, 0) position
    f32 step = 1.0f;                       ///< distance between neighbouring samples
};

/// out[y * width + x] = sample(origin.x + x * step, origin.y + y * step). threads: 0 or 1 = calling
/// thread only, n > 1 = up to n threads over row bands (identical values either way).
[[nodiscard]] Result<void> fill_noise_2d(const NoiseDesc& desc, const NoiseGrid& grid, std::span<f32> out, u32 threads = 1);

struct NoiseMapStats {
    f32 min = 0.0f;
    f32 max = 0.0f;
    f64 mean = 0.0;
    f64 stddev = 0.0;
    u64 hash = 0; ///< FNV-1a 64 over the f32 bit patterns (determinism checks)
};

[[nodiscard]] NoiseMapStats noise_map_stats(std::span<const f32> values) noexcept;

} // namespace yr::noise
