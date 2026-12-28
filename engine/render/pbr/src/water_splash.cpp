// Interactive water splashes: a tearing film and the droplets it sheds. The film and droplet motion is
// adapted from dxu/wobble-fx realistic-water (sheets.mjs, spray.mjs; MIT, THIRD_PARTY_LICENSES.md):
// every column of a film follows a stretch of the expanding rim, its rows leave the pool one after the
// other and fly ballistically, and a patch ruptures once it is old and thin enough.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <numbers>

namespace yr::render {

namespace pbr_detail {

namespace {

constexpr f32 kTau = 2.0f * std::numbers::pi_v<f32>;
constexpr f32 kGravity = 9.81f;
constexpr f32 kMaxStep = 1.0f / 60.0f;
constexpr f32 kMaxFilmAge = 0.45f;
constexpr f32 kMaxDropAge = 1.6f;
constexpr f32 kMinPower = 0.004f; ///< gentler touches only ripple
constexpr f32 kBowMps = 1.28f;    ///< a body faster than this throws a film off its flanks
constexpr f32 kBowEvery = 0.105f; ///< s

[[nodiscard]] constexpr usize point(u32 row, u32 col) noexcept {
    return static_cast<usize>(row) * kSplashAround + col % kSplashAround;
}

} // namespace

f32 WaterSplash::random() noexcept {
    seed_ = seed_ * 1664525u + 1013904223u;
    return static_cast<f32>(seed_ >> 8u) / 16777216.0f;
}

void WaterSplash::clear() {
    films_.clear();
    bursts_.clear();
    drops_.clear();
    trails_.clear();
}

void WaterSplash::launch(const Vec3& p, const Vec3& v, f32 radius, f32 age) {
    if (drops_.size() < kMaxSplashDrops) drops_.push_back({.position = p, .radius = radius, .velocity = v, .age = age});
}

void WaterSplash::cast_film(const Hit& hit) {
    if (films_.size() == kMaxSplashFilms) films_.erase(films_.begin());
    Film f{.hit = hit};
    const f32 strength = std::sqrt(hit.power);
    const f32 phase = hit.phase;
    f.columns.resize(kSplashAround);
    for (u32 i = 0; i < kSplashAround; ++i) {
        const f32 angle = kTau * static_cast<f32>(i) / static_cast<f32>(kSplashAround) + phase;
        const f32 b = angle + 0.11f * std::cos(4.0f * angle + phase);
        const f32 arc = 0.44f * std::sin(3.0f * b + phase) + 0.27f * std::cos(5.0f * b - phase) + 0.18f * std::sin(8.0f * b - 3.0f * phase);
        const f32 finger = 0.52f * std::cos(12.0f * angle - phase) + 0.33f * std::sin(19.0f * angle + phase) +
                           0.24f * std::cos(31.0f * angle + 2.0f * phase);
        Column c{.n = {std::cos(angle), std::sin(angle)},
                 .lift = strength * (hit.bow ? 1.99f : 2.16f) * (1.055f + 0.33f * arc + 0.136f * finger),
                 .side = 0.18f * std::cos(6.0f * b - phase) + 0.052f * std::sin(18.0f * angle + phase),
                 // A weak splash also spreads less.
                 .spread = std::min(1.3f * strength + 0.25f, 1.0f) *
                           (1.62f + 0.32f * std::cos(4.0f * b - 2.0f * phase) + 0.26f * arc + 0.091f * finger),
                 .start = 0.004f + 0.009f * (1.0f - arc),
                 .offset = std::min(strength, 1.0f) * (0.018f * arc + 0.007f * finger),
                 .arc = arc,
                 .finger = finger};
        c.end = c.start + strength * (hit.bow ? 0.131f : 0.16f) * (0.93f + 0.14f * arc);
        if (hit.bow) {
            // Two fans off the flanks, down to nothing behind the body.
            const f32 front = glm::dot(c.n, hit.velocity) / std::max(glm::length(hit.velocity), 1e-4f);
            const f32 lobe = std::max(0.0f, 1.0f - ((front - 0.54f) / 0.5f) * ((front - 0.54f) / 0.5f));
            c.lift *= 0.91f * lobe;
            c.spread *= 0.79f;
            c.active = lobe > 0.03f;
        }
        f.columns[i] = c;
    }
    f.tears_at.resize(kSplashPoints);
    f.margin.assign(kSplashPoints, 1.0f);
    f.origin.resize(kSplashPoints);
    f.velocity.resize(kSplashPoints);
    f.born.assign(kSplashPoints, u8{0});
    f.vertices.resize(kSplashPoints);
    // Thin spots stay attached to the moving liquid.
    for (u32 j = 0; j < kSplashRows; ++j) {
        const f32 u = static_cast<f32>(j) / static_cast<f32>(kSplashRows - 1u);
        for (u32 i = 0; i < kSplashAround; ++i) {
            const Column& c = f.columns[i];
            if (!c.active) continue;
            const f32 t = kTau * static_cast<f32>(i) / static_cast<f32>(kSplashAround) + phase;
            const f32 spots = 0.41f * std::sin(11.0f * t + u * 11.0f + phase) + 0.33f * std::sin(17.0f * t - u * 14.0f - phase) +
                              0.28f * std::cos(24.0f * t + u * 9.0f) + 0.15f * std::cos(38.0f * t - u * 23.0f - phase);
            f.tears_at[point(j, i)] = strength * (0.145f + 0.021f * c.arc + 0.017f * c.finger + 0.053f * spots + 0.045f * u +
                                                  (hit.bow ? 0.0f : 0.017f));
        }
    }
    films_.push_back(std::move(f));
}

void WaterSplash::impact(const Hit& hit, f32 droplets) {
    cast_film(hit);
    // Fast fine spray escapes before the film ruptures; a jet follows when the hollow closes.
    const u32 count = static_cast<u32>(std::ceil(21.0f * std::min(hit.power, 2.0f) * droplets));
    for (u32 i = 0; i < count; ++i) {
        const f32 theta = kTau * (static_cast<f32>(i) + 0.43f * signed_random()) / static_cast<f32>(count) + hit.phase;
        const f32 due = clock_ + 0.022f + 0.048f * random();
        const f32 lift = 1.84f + random();
        bursts_.push_back({.hit = hit, .due = due, .theta = theta, .lift = lift, .spread = 1.24f + 0.73f * random()});
    }
    if (hit.power < 0.25f) return;
    for (u32 i = 0; i < static_cast<u32>(std::ceil(4.0f * droplets)); ++i) {
        const f32 due = clock_ + 0.135f + 0.033f * random();
        const f32 theta = kTau * random();
        const f32 lift = 1.21f + 0.69f * random();
        bursts_.push_back({.hit = hit, .due = due, .theta = theta, .lift = lift, .spread = 0.23f + 0.48f * random(), .jet = true});
    }
}

void WaterSplash::shed(const Burst& b) {
    const Hit& h = b.hit;
    const Vec2 n(std::cos(b.theta), std::sin(b.theta));
    const f32 size = std::sqrt(h.power);
    const f32 rim = b.jet ? 0.0f : h.radius + h.rim_mps * 0.05f;
    const Vec2 base = h.center + h.axis * (b.jet ? signed_random() : std::clamp(3.0f * glm::dot(n, h.axis) / std::max(glm::length(h.axis), 1e-4f), -1.0f, 1.0f));
    for (int j = 0; j < 7; ++j) {
        const bool mist = !b.jet || j > 3;
        const f32 side = (mist ? 0.028f : 0.013f) * signed_random();
        const f32 radius = mist ? 0.0014f + 0.0022f * random() : 0.00245f + 0.0037f * random();
        const f32 tangent = (mist ? 0.48f : 0.135f) * size * signed_random();
        const f32 speed = size * (b.spread + (mist ? 0.62f : 0.21f) * signed_random());
        const f32 vy = std::clamp(size * (b.lift + (mist ? 0.93f : 0.38f) * signed_random()), 0.15f, 4.0f);
        const f32 out = std::max(rim + 0.018f * signed_random(), 0.0f);
        const Vec2 p = base + n * out + Vec2(-n.y, n.x) * side;
        const Vec2 v = n * speed + Vec2(-n.y, n.x) * tangent;
        launch({p.x, level_ + 0.5f * radius, p.y}, {v.x, vy, v.y}, radius * std::clamp(size, 0.5f, 1.2f), -0.015f * random());
    }
}

void WaterSplash::trail(const WaterRippleContact& c, f32 t, f32 strength, f32 droplets, f32 dt, f32 frame_dt) {
    const Vec3 from(c.from[0], c.from[1], c.from[2]);
    const Vec3 to(c.to[0], c.to[1], c.to[2]);
    const Vec3 v = (to - from) / frame_dt;
    const Vec3 p = glm::mix(from, to, t);
    const Vec2 flat(v.x, v.z);
    const f32 speed = glm::length(flat);
    const f32 size = std::clamp(c.radius / 0.2f, 0.25f, 1.5f);
    const f32 drive = std::min(2.65f, std::max(0.0f, speed - 0.38f) + 0.39f * std::abs(v.y)) * std::min(strength, 2.0f);
    if (drive < 0.025f) return;
    Trail& state = trails_[c.body];
    state.seen = frame_;
    const f32 heading = std::atan2(v.z, v.x);
    if (speed > kBowMps && clock_ >= state.next_bow) {
        state.next_bow = clock_ + kBowEvery;
        cast_film({.center = {p.x, p.z}, .radius = c.radius + 0.007f, .rim_mps = 0.26f,
                   .power = std::min(0.14f * speed * size * strength, 0.6f), .phase = heading + kTau * random(), .bow = true, .velocity = flat});
    }
    state.owed += (4.0f + 70.0f * drive) * size * droplets * dt;
    for (; state.owed >= 1.0f; state.owed -= 1.0f) {
        const f32 angle = heading + (signed_random() < 0.0f ? -1.0f : 1.0f) * (0.66f + 0.72f * random());
        const Vec2 n(std::cos(angle), std::sin(angle));
        const f32 kick = 0.17f + drive * (0.16f + 0.32f * random());
        const f32 vy = 0.12f + random() * (0.24f + 0.52f * drive);
        launch({p.x + n.x * (c.radius + 0.012f), level_, p.z + n.y * (c.radius + 0.012f)},
               {0.62f * v.x + n.x * kick, vy, 0.62f * v.z + n.y * kick}, 0.0014f + 0.0044f * random() * random() * std::min(size + 0.4f, 1.0f), 0.0f);
    }
}

void WaterSplash::move_film(Film& f, f32 dt) const {
    const Hit& h = f.hit;
    const f32 axis = glm::length(h.axis);
    for (u32 i = 0; i < kSplashAround; ++i) {
        const Column& c = f.columns[i];
        const f32 along = axis > 1e-4f ? std::clamp(3.0f * glm::dot(c.n, h.axis) / axis, -1.0f, 1.0f) : 0.0f;
        const Vec2 rim = h.center + h.axis * along + c.n * (h.radius + f.age * h.rim_mps + c.offset) + h.velocity * f.age;
        for (u32 j = 0; j < kSplashRows; ++j) {
            const usize k = point(j, i);
            const f32 u = static_cast<f32>(j) / static_cast<f32>(kSplashRows - 1u);
            const f32 a = f.age - c.start - u * (c.end - c.start);
            Vec3& out = f.vertices[k].position;
            if (a <= 0.0f || j == kSplashRows - 1u || !c.active) {
                out = {rim.x, level_ - 0.012f, rim.y}; // still in the pool
                continue;
            }
            if (f.born[k] == 0u) {
                f.born[k] = 1u;
                // The lip rolls out and down; the patch inside it reaches the top first.
                const f32 roll = std::exp(-9.0f * u);
                const f32 spread = c.spread * (1.0f - 0.28f * std::sin(std::numbers::pi_v<f32> * u)) + 0.255f * roll +
                                   0.077f * std::sin(11.0f * u + h.phase + 3.0f * c.arc) + 0.051f * std::sin(15.0f * u + 2.0f * c.finger);
                const f32 side = c.side * (1.0f - 0.9f * u) + 0.075f * std::sin(12.0f * u + 6.0f * c.arc);
                const Vec2 back = rim - (c.n * h.rim_mps + h.velocity) * std::min(a, dt);
                f.origin[k] = {back.x, level_ - 0.004f, back.y};
                f.velocity[k] = {c.n.x * spread - c.n.y * side + 0.76f * h.velocity.x,
                                 c.lift * (1.0f - 0.65f * u - 0.155f * roll) +
                                     std::min(1.0f, c.lift) * (0.085f * std::sin(8.0f * u + 3.0f * c.arc) + 0.036f * std::cos(19.0f * u + 4.0f * c.finger)),
                                 c.n.y * spread + c.n.x * side + 0.76f * h.velocity.y};
            }
            out = f.origin[k] + a * f.velocity[k];
            out.y -= 0.5f * kGravity * a * a;
        }
    }
}

bool WaterSplash::strain_film(Film& f, f32 droplets, f32 dt) {
    bool remains = false;
    const f32 shedding = std::min(1.0f, 0.15f + std::sqrt(f.hit.power)); // small films mostly fall back whole
    for (u32 j = 0; j < kSplashRows; ++j) {
        const f32 u = static_cast<f32>(j) / static_cast<f32>(kSplashRows - 1u);
        for (u32 i = 0; i < kSplashAround; ++i) {
            const usize k = point(j, i);
            const Column& c = f.columns[i];
            SplashFilmVertexGpu& v = f.vertices[k];
            // Local surface area: a patch that spreads thins and ruptures sooner.
            const Vec3 across = f.vertices[point(j, i + 1u)].position - f.vertices[point(j, i + kSplashAround - 1u)].position;
            const Vec3 down = f.vertices[point(std::min(j + 1u, kSplashRows - 1u), i)].position -
                              f.vertices[point(j == 0u ? 0u : j - 1u, i)].position;
            const Vec3 n = glm::cross(across, down);
            const f32 area = glm::length(n);
            v.normal = n / std::max(area, 1e-7f);
            v.stretch = std::min(4.0f, area / (0.000065f + 0.002f * f.hit.radius));
            const f32 old = f.margin[k];
            const f32 margin = f.margin[k] = std::min(f.tears_at[k] - f.age - 0.008f * v.stretch, old - 0.58f * dt);
            const f32 release = f.age - c.start - u * (c.end - c.start);
            v.edge = std::min({margin / 0.024f, release / 0.022f + 0.25f, 12.0f * u});
            remains = remains || margin > 0.0f;

            const bool bead = j == 1u && i % 3u == 0u && release >= 0.031f && release < 0.031f + dt && margin > 0.0f;
            const bool torn = old > 0.0f && margin <= 0.0f;
            if (!(bead || torn) || f.born[k] == 0u || release <= 0.005f || v.position.y < level_ + 0.006f) continue;
            // Fragments keep the torn patch's place and velocity.
            if (random() > (j == 0u || bead ? 0.76f : 0.079f) * droplets * shedding) continue;
            const f32 r = (0.0047f + 0.0045f * random()) / (1.0f + 0.113f * v.stretch) * std::clamp(std::sqrt(f.hit.power), 0.45f, 1.1f);
            Vec3 speed = f.velocity[k] - Vec3(0.0f, kGravity * release, 0.0f);
            if (bead) speed.y += 0.09f + 0.56f * random() * std::min(1.0f, std::sqrt(f.hit.power));
            const auto jitter = [&](f32 xz, f32 y) {
                const f32 jx = signed_random(), jy = signed_random(), jz = signed_random();
                return speed + Vec3(xz * jx, y * jy, xz * jz);
            };
            launch(v.position, jitter(0.17f, 0.24f), r, -dt);
            if (random() < 0.61f) launch(v.position, jitter(0.36f, 0.57f), 0.48f * r, -dt);
        }
    }
    return remains;
}

void WaterSplash::step_films(f32 droplets, f32 dt) {
    std::erase_if(films_, [&](Film& f) {
        f.age += dt;
        if (f.age > kMaxFilmAge) return true;
        move_film(f, dt);
        return !strain_film(f, droplets, dt);
    });
}

void WaterSplash::step_drops(f32 dt) {
    std::erase_if(drops_, [&](SplashDropGpu& d) {
        d.age += dt;
        const f32 s = std::clamp(d.age, 0.0f, dt);
        d.position += s * d.velocity;
        d.position.y -= 0.5f * kGravity * s * s;
        d.velocity.y -= kGravity * s;
        d.velocity *= std::exp(-0.00185f * s / d.radius); // air drag, stronger on fine mist
        return d.age > kMaxDropAge || (d.position.y < level_ && d.age > 0.024f);
    });
}

void WaterSplash::step(std::span<const WaterRippleContact> contacts, f32 level, f32 strength, f32 droplets, f32 dt) {
    if (level != level_) clear();
    level_ = level;
    if (!(dt > 0.0f)) return;
    ++frame_;
    // The circles of one body that fall in together make one splash.
    std::vector<u64> done;
    for (const WaterRippleContact& c : contacts) {
        if (!(c.impact_mps > 0.0f) || std::ranges::find(done, c.body) != done.end()) continue;
        done.push_back(c.body);
        const Vec2 first(c.to[0], c.to[2]);
        Vec2 last = first;
        f32 speed = 0.0f;
        for (const WaterRippleContact& q : contacts) {
            if (q.body != c.body || !(q.impact_mps > 0.0f)) continue;
            speed = std::max(speed, q.impact_mps);
            last = {q.to[0], q.to[2]}; // the runtime lists them along the body
        }
        const Vec2 axis = 0.5f * (last - first);
        const f32 power = strength * std::min(speed / 5.0f, 1.6f) * std::clamp((c.radius + 0.5f * glm::length(axis)) / 0.2f, 0.1f, 1.5f);
        if (power < kMinPower) continue;
        impact({.center = 0.5f * (first + last), .axis = axis, .radius = c.radius, .rim_mps = 0.45f * std::min(1.0f, std::sqrt(power)),
                .power = power, .phase = static_cast<f32>(++hits_ % 1024u) * 2.39996f},
               droplets);
    }
    const u32 steps = std::max(1u, static_cast<u32>(std::ceil(dt / kMaxStep - 1e-3f)));
    const f32 h = dt / static_cast<f32>(steps);
    for (u32 i = 0; i < steps; ++i) {
        clock_ += h;
        for (const WaterRippleContact& c : contacts) {
            trail(c, static_cast<f32>(i + 1u) / static_cast<f32>(steps), strength, droplets, h, dt);
        }
        step_films(droplets, h);
        std::erase_if(bursts_, [&](const Burst& b) {
            if (b.due > clock_) return false;
            shed(b);
            return true;
        });
        step_drops(h);
    }
    std::erase_if(trails_, [&](const auto& t) { return t.second.seen + 60u < frame_; });
}

std::vector<SplashFilmVertexGpu> WaterSplash::film_vertices() const {
    std::vector<SplashFilmVertexGpu> out;
    out.reserve(films_.size() * kSplashPoints);
    for (const Film& f : films_) out.insert(out.end(), f.vertices.begin(), f.vertices.end());
    return out;
}

} // namespace pbr_detail

void PbrPipeline::Impl::destroy_water_splash(rhi::IRhiDevice& device) {
    auto& s = water.splash;
    for (auto& p : s.pso) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    for (auto& h : s.shaders) {
        if (h.is_valid()) device.destroy_shader(h);
    }
    s = {};
}

Result<void> PbrPipeline::Impl::compile_water_splash(rhi::IRhiDevice& device) {
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return std::unexpected(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return std::unexpected(compiler.error());
    auto& s = water.splash;
    constexpr std::array<const char*, 4> entries{"vs_film", "fs_film", "vs_drop", "fs_drop"};
    for (usize i = 0; i < entries.size(); ++i) {
        auto res = pbr_detail::compile_pbr_shader(device, **compiler, *dir, "water_splash.slang", entries[i],
                                                  i % 2u == 0u ? rhi::ShaderStage::Vertex : rhi::ShaderStage::Fragment, entries[i],
                                                  desc.reversed_z);
        if (!res) return std::unexpected(res.error());
        s.shaders[i] = *res;
    }
    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> bindings = {{.binding = 0, .kind = K::ConstantBuffer}, {.binding = 1, .kind = K::StorageBufferSrv}};
    for (u32 b = 2; b <= 6; ++b) bindings.push_back({.binding = b, .is_texture = true, .kind = K::TextureSrv});
    bindings.push_back({.binding = 7, .kind = K::Sampler});
    for (usize i = 0; i < s.pso.size(); ++i) {
        auto pso = device.create_graphics_pipeline({
            .vertex_shader = s.shaders[2u * i],
            .fragment_shader = s.shaders[2u * i + 1u],
            .bindings = bindings,
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = i == 0u ? "pbr_water_splash_film_pso" : "pbr_water_splash_drop_pso",
            .blend_enable = true,
            .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
            .blend_equation = rhi::BlendEquation::Premultiplied,
        });
        if (!pso) return std::unexpected(pso.error());
        s.pso[i] = *pso;
    }
    return {};
}

void PbrPipeline::Impl::update_water_splash(rhi::IRhiDevice& device, const PbrWaterData* body, f32 dt) {
    auto& s = water.splash;
    const f32 strength = body != nullptr && water_body_drawable(*body) && std::isfinite(body->splash_strength)
                             ? std::clamp(body->splash_strength, 0.0f, 4.0f)
                             : 0.0f;
    if (!(strength > 0.0f) || s.failed) {
        s.sim.clear();
        return;
    }
    if (!s.pso[1].is_valid()) { // with the scene, not at the first splash
        if (auto r = compile_water_splash(device); !r) {
            log_warn("Water splash pipeline compile failed; splashes are not drawn: " + r.error().message);
            destroy_water_splash(device);
            s.failed = true;
            return;
        }
    }
    const f32 droplets = std::isfinite(body->splash_droplets) ? std::clamp(body->splash_droplets, 0.0f, 4.0f) : 1.0f;
    // The level goes on under the ground around a pool: only what is inside the body splashes.
    const auto region = pbr_detail::water_region(*body);
    std::vector<WaterRippleContact> contacts;
    std::ranges::copy_if(water.ripple.frame.contacts, std::back_inserter(contacts), [&](const WaterRippleContact& q) {
        const f32 x = q.to[0], z = q.to[2];
        const auto& [rect, disc] = region;
        return std::isfinite(q.from[0] + q.from[1] + q.from[2] + x + q.to[1] + z + q.radius + q.impact_mps) &&
               (rect[2] <= rect[0] || (x >= rect[0] && x <= rect[2] && z >= rect[1] && z <= rect[3])) &&
               (disc[2] <= 0.0f || std::hypot(x - disc[0], z - disc[1]) <= disc[2]);
    });
    s.sim.step(contacts, body->sea_level_y, strength, droplets, dt);
}

Result<void> PbrPipeline::Impl::render_water_splash(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                                    const PbrCameraData& camera, const PbrLightData& lights, const IblResources& ibl,
                                                    rhi::TextureHandle depth, rhi::TextureHandle hdr_lit, u32 width, u32 height) {
    const auto& s = water.splash;
    const PbrWaterData* body = ripple_body();
    if (!s.sim.live() || !s.pso[1].is_valid() || body == nullptr) return {};
    // The water the splash stands on shows through it.
    if (auto r = snapshot_texture(device, cmd_list, scene_color_copy, hdr_lit, width, height, rhi::Format::RGBA16_FLOAT,
                                  "pbr_scene_color_copy");
        !r) return r;
    const Vec3 sun_ray(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 sun_len = glm::length(sun_ray);
    const Vec3 to_sun = std::isfinite(sun_len) && sun_len > 1e-5f ? -sun_ray / sun_len : glm::normalize(Vec3(-0.4f, 0.8f, -0.3f));
    const f32 sun_scale = std::max(0.0f, lights.sun.intensity_lux) / 30000.0f;
    const bool has_ibl = ibl.irradiance_cubemap.is_valid() && ibl.prefilter_cubemap.is_valid();
    const auto& rp = water.ripple;
    const bool ripple = rp.active && rp.ready;
    const auto cloud = pbr_detail::cloud_shadow_constants(atmo.frame);
    const auto& vm = camera.view;
    const pbr_detail::WaterSplashConstantsGpu c{
        .view_proj = camera.view_proj,
        .camera_level = {camera.position[0], camera.position[1], camera.position[2], body->sea_level_y},
        .to_sun = {to_sun.x, to_sun.y, to_sun.z, 2.0f / (std::max(std::abs(camera.proj[5]), 1e-3f) * static_cast<f32>(height))},
        .sun_radiance = {lights.sun.color[0] * sun_scale, lights.sun.color[1] * sun_scale, lights.sun.color[2] * sun_scale,
                         std::bit_cast<f32>((has_ibl ? 1u : 0u) | (ripple ? 2u : 0u))},
        .screen = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), prefilter_max_mip_for(ibl), 0.0f},
        .sky_params = pbr_detail::sky_params_of(camera),
        .right = {vm[0], vm[4], vm[8], 0.0f},
        .up = {vm[1], vm[5], vm[9], 0.0f},
        .ripple = ripple ? std::array<f32, 4>{static_cast<f32>(static_cast<f64>(rp.corner[0]) * rp.cell),
                                              static_cast<f32>(static_cast<f64>(rp.corner[1]) * rp.cell),
                                              1.0f / (rp.cell * static_cast<f32>(rp.side)), 0.0f}
                         : std::array<f32, 4>{},
        .cloud_params = cloud.params,
        .cloud_base = cloud.base,
    };
    auto cb = ubo_arena.upload(device, pbr_detail::as_bytes(c));
    if (!cb) return std::unexpected(cb.error());
    const auto upload = [&](const auto& items) {
        return instance_arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(items.data()), items.size() * sizeof(items[0])));
    };
    const auto films = s.sim.film_vertices();
    const auto drops = s.sim.drops();
    auto film_buf = upload(films);
    if (!film_buf) return std::unexpected(film_buf.error());
    auto drop_buf = upload(drops);
    if (!drop_buf) return std::unexpected(drop_buf.error());

    cmd_list.begin_render_pass({
        .color_targets = {hdr_lit},
        .clear_colors = {{.should_clear = false}},
        .depth_target = depth,
        .clear_depth = false,
        .width = width,
        .height = height,
        .debug_name = "pbr_water_splash",
    });
    const auto draw = [&](usize pso, const pbr_detail::BufferSlice& items, u32 vertices) {
        if (vertices == 0u) return;
        cmd_list.set_pipeline(s.pso[pso]);
        cmd_list.set_uniform_buffer(0, 0, cb->buffer, cb->offset_bytes, cb->size_bytes);
        cmd_list.set_storage_buffer(0, 1, items.buffer, items.offset_bytes, items.size_bytes);
        cmd_list.set_texture(0, 2, scene_color_copy);
        cmd_list.set_texture(0, 3, has_ibl ? ibl.prefilter_cubemap : fallback_cube_tex);
        cmd_list.set_texture(0, 4, has_ibl ? ibl.irradiance_cubemap : fallback_cube_tex);
        cmd_list.set_texture(0, 5, ripple ? rp.field : fallback_black_tex);
        cmd_list.set_texture(0, 6, pbr_detail::cloud_shadow_on(atmo.frame) ? atmo.frame.cloud_shadow : fallback_white_tex);
        cmd_list.set_sampler(0, 7, linear_clamp_sampler);
        cmd_list.draw({.vertex_count = vertices});
    };
    draw(0, *film_buf, static_cast<u32>(s.sim.film_count()) * pbr_detail::kSplashAround * (pbr_detail::kSplashRows - 1u) * 6u);
    draw(1, *drop_buf, static_cast<u32>(drops.size()) * 6u);
    cmd_list.end_render_pass();
    return {};
}

PbrWaterSplashInfo PbrPipeline::water_splash_info() const noexcept {
    if (!impl_) return {};
    const auto& s = impl_->water.splash.sim;
    return {.films = static_cast<u32>(s.film_count()), .droplets = static_cast<u32>(s.drops().size())};
}

} // namespace yr::render
