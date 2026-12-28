#pragma once

// Interactive water splashes (water_splash.cpp): the film a body throws up when it falls in or ploughs
// through the surface, and the droplets that tear off it. Simulated on the CPU (deterministic), drawn by
// shaders/pbr/water_splash.slang. Included by water_internal.hpp.
#include "yunreal/render/pbr_passes.hpp"

#include <array>
#include <span>
#include <unordered_map>
#include <vector>

namespace yr::render::pbr_detail {

/// struct FilmVertex (water_splash.slang): kSplashAround x kSplashRows per film, row 0 = the lip.
struct SplashFilmVertexGpu {
    Vec3 position{0.0f};
    f32 edge = 0.0f; ///< 0 = torn here
    Vec3 normal{0.0f};
    f32 stretch = 0.0f;
};
static_assert(sizeof(SplashFilmVertexGpu) == 32);

/// struct Droplet (water_splash.slang).
struct SplashDropGpu {
    Vec3 position{0.0f};
    f32 radius = 0.0f;
    Vec3 velocity{0.0f};
    f32 age = 0.0f;
};
static_assert(sizeof(SplashDropGpu) == 32);

inline constexpr u32 kSplashAround = 192;
inline constexpr u32 kSplashRows = 17;
inline constexpr u32 kSplashPoints = kSplashAround * kSplashRows;
inline constexpr usize kMaxSplashFilms = 6;
inline constexpr usize kMaxSplashDrops = 2048;

class WaterSplash {
public:
    /// Advances by `dt` seconds. `strength` 1 = natural, `droplets` scales their number.
    void step(std::span<const WaterRippleContact> contacts, f32 level, f32 strength, f32 droplets, f32 dt);
    void clear();
    [[nodiscard]] bool live() const noexcept { return !films_.empty() || !drops_.empty(); }
    [[nodiscard]] usize film_count() const noexcept { return films_.size(); }
    [[nodiscard]] std::span<const SplashDropGpu> drops() const noexcept { return drops_; }
    /// Every film's vertices in a row (kSplashPoints each).
    [[nodiscard]] std::vector<SplashFilmVertexGpu> film_vertices() const;

private:
    /// A body hitting the surface (`bow` false) or ploughing along it.
    struct Hit {
        Vec2 center{0.0f};
        Vec2 axis{0.0f}; ///< half length of a long body beyond its radius
        f32 radius = 0.1f;
        f32 rim_mps = 0.0f; ///< the ring the film stands on runs outward
        f32 power = 0.0f;   ///< 1 = a 0.4 m ball at 5 m/s
        f32 phase = 0.0f;
        bool bow = false;
        Vec2 velocity{0.0f};
    };
    struct Column {
        Vec2 n{0.0f};
        f32 lift = 0.0f, side = 0.0f, spread = 0.0f, start = 0.0f, end = 0.0f, offset = 0.0f, arc = 0.0f, finger = 0.0f;
        bool active = true;
    };
    struct Film {
        Hit hit;
        f32 age = 0.0f;
        std::vector<Column> columns;
        std::vector<f32> tears_at; ///< age each material point ruptures at
        std::vector<f32> margin;   ///< time left to it
        std::vector<Vec3> origin;  ///< where and how fast the point left the pool
        std::vector<Vec3> velocity;
        std::vector<u8> born;
        std::vector<SplashFilmVertexGpu> vertices;
    };
    /// Fine spray that leaves the crown a moment after the hit.
    struct Burst {
        Hit hit;
        f32 due = 0.0f;
        f32 theta = 0.0f, lift = 0.0f, spread = 0.0f;
        bool jet = false; ///< from the middle, when the hollow closes
    };
    struct Trail {
        f32 owed = 0.0f;
        f32 next_bow = 0.0f;
        u64 seen = 0;
    };

    [[nodiscard]] f32 random() noexcept;
    [[nodiscard]] f32 signed_random() noexcept { return 2.0f * random() - 1.0f; }
    void launch(const Vec3& p, const Vec3& v, f32 radius, f32 age);
    void cast_film(const Hit& hit);
    void impact(const Hit& hit, f32 droplets);
    void trail(const WaterRippleContact& c, f32 t, f32 strength, f32 droplets, f32 dt, f32 frame_dt);
    void shed(const Burst& b);
    void move_film(Film& f, f32 dt) const;
    [[nodiscard]] bool strain_film(Film& f, f32 droplets, f32 dt);
    void step_films(f32 droplets, f32 dt);
    void step_drops(f32 dt);

    f32 level_ = 0.0f;
    f32 clock_ = 0.0f;
    u64 frame_ = 0;
    u32 seed_ = 20293u;
    u32 hits_ = 0;
    std::vector<Film> films_;
    std::vector<Burst> bursts_;
    std::vector<SplashDropGpu> drops_;
    std::unordered_map<u64, Trail> trails_;
};

/// cbuffer SplashConstants (water_splash.slang).
struct alignas(16) WaterSplashConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 4> camera_level{}; ///< xyz: camera, w: water level
    std::array<f32, 4> to_sun{};       ///< xyz: toward the sun, w: metres per pixel per metre of depth
    std::array<f32, 4> sun_radiance{}; ///< rgb, w: flags (1 = IBL, 2 = ripple field)
    std::array<f32, 4> screen{};       ///< xy: 1 / resolution, z: prefilter max mip
    std::array<f32, 4> sky_params{};
    std::array<f32, 4> right{}; ///< camera axes in the world
    std::array<f32, 4> up{};
    std::array<f32, 4> ripple{}; ///< xy: ripple grid corner, z: 1 / extent
    std::array<f32, 4> cloud_params{};
    std::array<f32, 4> cloud_base{};
};
static_assert(sizeof(WaterSplashConstantsGpu) == 224);

struct WaterSplashState {
    WaterSplash sim{};
    std::array<rhi::ShaderHandle, 4> shaders{}; ///< film vs, fs, drop vs, fs
    std::array<rhi::PipelineHandle, 2> pso{};   ///< film, drop
    bool failed = false;
};

} // namespace yr::render::pbr_detail
