// Phase I-4: fluid textures for materials and UI (see fluid_texture.hpp).
#include "yunreal/render/fluid_texture.hpp"

#include "fluid_sim.hpp"
#include "yunreal/render/vfx_flipbook.hpp"

#include <algorithm>
#include <chrono>
#include <future>
#include <numbers>
#include <optional>
#include <utility>

namespace yr::render {

namespace {

using fluid_detail::kDt;

constexpr u32 kBlendFrames = 16;
constexpr u32 kInkSteps = 4;     // 12 frames per second: a 5.3 s loop
constexpr u32 kInkWarmup = 240;  // 5 s: the dyes have folded into each other
constexpr f32 kViscosityStep = 1.0f / 20.0f;

[[nodiscard]] f32 quantized(f32 viscosity) { return std::round(viscosity / kViscosityStep) * kViscosityStep; }

/// Two dyes in a periodic box, pushed around by stirrers on closed orbits. The orbits repeat with the
/// recorded loop, so the cross-fade at its end joins similar flows.
class InkSim {
public:
    InkSim(u32 n, f32 viscosity, u32 seed)
        : n_(n), viscosity_(viscosity), seed_(seed), u_(cells()), v_(cells()), a_(cells()), b_(cells()), tmp_(cells()),
          tmp2_(cells()), div_(cells()), pr_(cells()), curl_(cells()) {}

    void step(u32 index) {
        stir(index);
        confine();
        advect(u_, v_, tmp_, tmp2_, 0.9995f);
        u_.swap(tmp_);
        v_.swap(tmp2_);
        if (viscosity_ > 0.0f) {
            fluid_detail::diffuse(u_, tmp_, n_, viscosity_, true);
            fluid_detail::diffuse(v_, tmp_, n_, viscosity_, true);
        }
        project();
        const f32 fade = std::exp(-0.45f * kDt);
        advect(a_, b_, tmp_, tmp2_, fade);
        a_.swap(tmp_);
        b_.swap(tmp2_);
    }

    [[nodiscard]] std::array<f32, 4> texel(u32 i, u32 row) const {
        const usize c = at(i, n_ - 1u - row);
        const f32 total = a_[c] + b_[c];
        const f32 shift = kDt * static_cast<f32>(kInkSteps);
        const f32 mx = std::clamp(u_[c] * shift, -kVfxFlipbookMaxMotion, kVfxFlipbookMaxMotion);
        const f32 my = std::clamp(-v_[c] * shift, -kVfxFlipbookMaxMotion, kVfxFlipbookMaxMotion);
        return {a_[c] / (total + 0.05f), 1.0f - std::exp(-1.6f * total), 0.5f + mx / (2.0f * kVfxFlipbookMaxMotion),
                0.5f + my / (2.0f * kVfxFlipbookMaxMotion)};
    }

private:
    [[nodiscard]] usize cells() const { return static_cast<usize>(n_) * n_; }
    [[nodiscard]] usize at(u32 i, u32 j) const { return static_cast<usize>(j) * n_ + i; }
    [[nodiscard]] u32 prev(u32 i) const { return i > 0 ? i - 1u : n_ - 1u; }
    [[nodiscard]] u32 next(u32 i) const { return i + 1u < n_ ? i + 1u : 0u; }

    void stir(u32 index) {
        constexpr u32 kStirrers = 5;
        constexpr f32 kTau = 2.0f * std::numbers::pi_v<f32>;
        const f32 nf = static_cast<f32>(n_);
        const f32 phase = kTau * static_cast<f32>(index) / static_cast<f32>(kInkSteps * kFluidTextureFrames);
        for (u32 k = 0; k < kStirrers; ++k) {
            const auto h = [&](u32 slot) { return fluid_detail::hash01(k + 1u, slot, seed_ + 17u); };
            const f32 turn = (k & 1u) != 0u ? -1.0f : 1.0f;
            const f32 angle = turn * phase + kTau * h(0);
            const f32 orbit = 0.1f + 0.14f * h(1);
            const f32 cx = h(2) + orbit * std::cos(angle);
            const f32 cy = h(3) + orbit * std::sin(angle);
            const f32 speed = 0.32f + 0.2f * h(4);
            const f32 du = -turn * std::sin(angle) * speed;
            const f32 dv = turn * std::cos(angle) * speed;
            const f32 radius = 0.06f + 0.05f * h(5);
            std::vector<f32>& dye = (k & 1u) != 0u ? b_ : a_;
            for (u32 j = 0; j < n_; ++j) {
                f32 dy = (static_cast<f32>(j) + 0.5f) / nf - cy;
                dy -= std::round(dy);
                if (std::abs(dy) > radius) continue;
                for (u32 i = 0; i < n_; ++i) {
                    f32 dx = (static_cast<f32>(i) + 0.5f) / nf - cx;
                    dx -= std::round(dx);
                    const f32 r2 = (dx * dx + dy * dy) / (radius * radius);
                    if (r2 >= 1.0f) continue;
                    const f32 w = (1.0f - r2) * (1.0f - r2);
                    const usize c = at(i, j);
                    const f32 pull = w * 6.0f * kDt;
                    u_[c] += (du - u_[c]) * pull;
                    v_[c] += (dv - v_[c]) * pull;
                    dye[c] += w * 5.0f * kDt;
                }
            }
        }
    }

    void confine() {
        const f32 gain = 5.0f * (1.0f - viscosity_);
        if (gain <= 0.0f) return;
        const f32 half_inv_h = 0.5f * static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                curl_[at(i, j)] = (v_[at(next(i), j)] - v_[at(prev(i), j)] - u_[at(i, next(j))] + u_[at(i, prev(j))]) * half_inv_h;
            }
        }
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const f32 gx = std::abs(curl_[at(next(i), j)]) - std::abs(curl_[at(prev(i), j)]);
                const f32 gy = std::abs(curl_[at(i, next(j))]) - std::abs(curl_[at(i, prev(j))]);
                const f32 k = gain * kDt / (static_cast<f32>(n_) * (std::sqrt(gx * gx + gy * gy) + 1e-5f));
                const usize c = at(i, j);
                u_[c] += k * gy * curl_[c];
                v_[c] -= k * gx * curl_[c];
            }
        }
    }

    /// Semi-Lagrangian step of two fields at once (periodic bilinear lookup).
    void advect(const std::vector<f32>& f, const std::vector<f32>& g, std::vector<f32>& out_f, std::vector<f32>& out_g,
                f32 scale) const {
        const f32 nf = static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                const usize c = at(i, j);
                f32 x = static_cast<f32>(i) - u_[c] * kDt * nf;
                f32 y = static_cast<f32>(j) - v_[c] * kDt * nf;
                x -= std::floor(x / nf) * nf;
                y -= std::floor(y / nf) * nf;
                const u32 i0 = (std::min)(static_cast<u32>(x), n_ - 1u);
                const u32 j0 = (std::min)(static_cast<u32>(y), n_ - 1u);
                const f32 sx = x - static_cast<f32>(i0);
                const f32 sy = y - static_cast<f32>(j0);
                const usize c00 = at(i0, j0), c10 = at(next(i0), j0), c01 = at(i0, next(j0)), c11 = at(next(i0), next(j0));
                const f32 w00 = (1.0f - sx) * (1.0f - sy), w10 = sx * (1.0f - sy), w01 = (1.0f - sx) * sy, w11 = sx * sy;
                out_f[c] = (f[c00] * w00 + f[c10] * w10 + f[c01] * w01 + f[c11] * w11) * scale;
                out_g[c] = (g[c00] * w00 + g[c10] * w10 + g[c01] * w01 + g[c11] * w11) * scale;
            }
        }
    }

    void project() {
        const f32 h = 1.0f / static_cast<f32>(n_);
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                div_[at(i, j)] = -0.5f * h * (u_[at(next(i), j)] - u_[at(prev(i), j)] + v_[at(i, next(j))] - v_[at(i, prev(j))]);
            }
        }
        // The last pressure is a good first guess: the box has no open boundary to pin it down.
        for (u32 it = 0; it < fluid_detail::kPressureIterations; ++it) {
            for (u32 parity = 0; parity < 2; ++parity) {
                for (u32 j = 0; j < n_; ++j) {
                    for (u32 i = (j + parity) & 1u; i < n_; i += 2) {
                        pr_[at(i, j)] = 0.25f * (div_[at(i, j)] + pr_[at(prev(i), j)] + pr_[at(next(i), j)] +
                                                 pr_[at(i, prev(j))] + pr_[at(i, next(j))]);
                    }
                }
            }
        }
        for (u32 j = 0; j < n_; ++j) {
            for (u32 i = 0; i < n_; ++i) {
                u_[at(i, j)] -= 0.5f * (pr_[at(next(i), j)] - pr_[at(prev(i), j)]) / h;
                v_[at(i, j)] -= 0.5f * (pr_[at(i, next(j))] - pr_[at(i, prev(j))]) / h;
            }
        }
    }

    u32 n_;
    f32 viscosity_;
    u32 seed_;
    std::vector<f32> u_, v_, a_, b_, tmp_, tmp2_, div_, pr_, curl_;
};

[[nodiscard]] u8 to_u8(f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

/// 64 looping frames: the first kBlendFrames fade in from the continuation of the recording.
[[nodiscard]] std::vector<std::vector<u8>> loop_frames(const std::vector<std::vector<std::array<f32, 4>>>& frames) {
    std::vector<std::vector<u8>> out(kFluidTextureFrames);
    for (u32 k = 0; k < kFluidTextureFrames; ++k) {
        const auto& a = frames[k];
        const auto* b = k < kBlendFrames ? &frames[k + kFluidTextureFrames] : nullptr;
        const f32 w = (static_cast<f32>(k) + 0.5f) / static_cast<f32>(kBlendFrames);
        out[k].resize(a.size() * 4u);
        for (usize i = 0; i < a.size(); ++i) {
            for (usize c = 0; c < 4; ++c) {
                out[k][i * 4u + c] = to_u8(b ? (*b)[i][c] + (a[i][c] - (*b)[i][c]) * w : a[i][c]);
            }
        }
    }
    return out;
}

[[nodiscard]] std::vector<u8> half_size(const std::vector<u8>& src, u32 size) {
    const u32 half = size / 2u;
    std::vector<u8> out(static_cast<usize>(half) * half * 4u);
    for (u32 y = 0; y < half; ++y) {
        for (u32 x = 0; x < half; ++x) {
            for (u32 c = 0; c < 4; ++c) {
                const auto s = [&](u32 dx, u32 dy) {
                    return static_cast<u32>(src[(static_cast<usize>(y * 2u + dy) * size + x * 2u + dx) * 4u + c]);
                };
                out[(static_cast<usize>(y) * half + x) * 4u + c] = static_cast<u8>((s(0, 0) + s(1, 0) + s(0, 1) + s(1, 1) + 2u) / 4u);
            }
        }
    }
    return out;
}

} // namespace

Result<FluidTextureImage> bake_fluid_texture(const FluidTextureDesc& desc) {
    if (std::ranges::find(kFluidTextureSources, desc.source) == kFluidTextureSources.end()) {
        return make_error(ErrorCode::InvalidArgument,
                          "Unknown fluid source '" + desc.source + "'. Fix: use \"ink\", \"smoke\" or \"fire\".");
    }
    const u32 n = desc.resolution;
    if (n != 32u && n != 64u && n != 128u && n != 256u) {
        return make_error(ErrorCode::InvalidArgument, "Fluid texture resolution must be 32, 64, 128 or 256.");
    }
    if (!(desc.viscosity >= 0.0f && desc.viscosity <= 1.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Fluid viscosity must be 0 to 1.");
    }
    const f32 viscosity = quantized(desc.viscosity);
    std::vector<std::vector<std::array<f32, 4>>> frames;
    frames.reserve(kFluidTextureFrames + kBlendFrames);
    FluidTextureImage image{.resolution = n};
    u32 index = 0;
    if (desc.source == "ink") {
        InkSim sim(n, viscosity, desc.seed);
        for (; index < kInkWarmup; ++index) sim.step(index);
        for (u32 k = 0; k < kFluidTextureFrames + kBlendFrames; ++k) {
            for (u32 s = 0; s < kInkSteps; ++s) sim.step(index++);
            auto& f = frames.emplace_back(static_cast<usize>(n) * n);
            for (u32 row = 0; row < n; ++row) {
                for (u32 i = 0; i < n; ++i) f[static_cast<usize>(row) * n + i] = sim.texel(i, row);
            }
        }
        image.frames_per_second = 1.0f / (kDt * static_cast<f32>(kInkSteps));
    } else {
        auto params = fluid_detail::params_for(desc.source);
        params.viscosity = viscosity;
        fluid_detail::FluidSim sim(n, params, desc.seed);
        for (; index < 120u; ++index) sim.step(index);
        for (u32 k = 0; k < kFluidTextureFrames + kBlendFrames; ++k) {
            for (u32 s = 0; s < fluid_detail::kStepsPerFrame; ++s) sim.step(index++);
            frames.push_back(fluid_detail::record(sim, desc.source == "smoke"));
        }
        image.frames_per_second = 1.0f / (kDt * static_cast<f32>(fluid_detail::kStepsPerFrame));
    }
    for (u32 s = n; s >= 1u; s /= 2u) ++image.mips;
    image.levels.reserve(static_cast<usize>(kFluidTextureFrames) * image.mips);
    for (auto& frame : loop_frames(frames)) {
        image.levels.push_back(std::move(frame));
        for (u32 size = n; size > 1u; size /= 2u) image.levels.push_back(half_size(image.levels.back(), size));
    }
    return image;
}

struct FluidTextureCache::Impl {
    struct Entry {
        FluidTextureDesc desc;
        std::future<Result<FluidTextureImage>> bake;
        FluidTexture texture;
        std::optional<Error> error;
        u64 bytes = 0;
        u64 last_use = 0;
    };
    struct Retired {
        rhi::TextureHandle texture;
        u64 ready_epoch = 0;
    };
    std::vector<Entry> entries;
    std::vector<Retired> retired;
    u64 clock = 0;

    [[nodiscard]] static Result<void> upload(rhi::IRhiDevice& device, const FluidTextureImage& image, Entry& e) {
        auto tex = device.create_texture({.width = image.resolution, .height = image.resolution, .mip_levels = image.mips,
                                          .format = rhi::Format::RGBA8_UNORM, .debug_name = "fluid_texture_" + e.desc.source,
                                          .array_size = kFluidTextureFrames});
        if (!tex) return std::unexpected(tex.error());
        for (u32 f = 0; f < kFluidTextureFrames; ++f) {
            for (u32 m = 0; m < image.mips; ++m) {
                const auto& level = image.levels[static_cast<usize>(f) * image.mips + m];
                if (auto r = device.upload_texture_slice(*tex, level, m, f); !r) {
                    device.destroy_texture(*tex);
                    return r;
                }
                e.bytes += level.size();
            }
        }
        e.texture = {.texture = *tex, .frames_per_second = image.frames_per_second};
        return {};
    }

    void evict(rhi::IRhiDevice& device) {
        const u64 completed = device.completed_submission_count();
        std::erase_if(retired, [&](const Retired& r) {
            if (completed < r.ready_epoch) return false;
            device.destroy_texture(r.texture);
            return true;
        });
        while (entries.size() > kMaxTextures) {
            // A running bake is never dropped: its future would block here.
            auto oldest = entries.end();
            for (auto it = entries.begin(); it != entries.end(); ++it) {
                if (!it->bake.valid() && (oldest == entries.end() || it->last_use < oldest->last_use)) oldest = it;
            }
            if (oldest == entries.end() || oldest->last_use + kMaxTextures >= clock) return; // all in use
            if (oldest->texture.texture.is_valid()) retired.push_back({oldest->texture.texture, completed + 3u});
            entries.erase(oldest);
        }
    }
};

FluidTextureCache::FluidTextureCache() = default;
FluidTextureCache::~FluidTextureCache() = default;
FluidTextureCache::FluidTextureCache(FluidTextureCache&&) noexcept = default;
FluidTextureCache& FluidTextureCache::operator=(FluidTextureCache&&) noexcept = default;

Result<FluidTexture> FluidTextureCache::acquire(rhi::IRhiDevice& device, const FluidTextureDesc& request, bool wait) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    FluidTextureDesc desc = request;
    desc.viscosity = std::isfinite(desc.viscosity) ? quantized(std::clamp(desc.viscosity, 0.0f, 1.0f)) : 0.0f;
    ++impl_->clock;
    auto it = std::ranges::find(impl_->entries, desc, &Impl::Entry::desc);
    if (it == impl_->entries.end()) {
        impl_->entries.push_back({.desc = desc});
        it = std::prev(impl_->entries.end());
        it->bake = std::async(std::launch::async, [desc] { return bake_fluid_texture(desc); });
    }
    it->last_use = impl_->clock;
    if (it->bake.valid() && (wait || it->bake.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        const auto image = it->bake.get();
        if (!image) {
            it->error = image.error();
        } else if (auto r = Impl::upload(device, *image, *it); !r) {
            it->error = r.error();
        }
    }
    if (it->error) return std::unexpected(*it->error);
    const FluidTexture result = it->texture;
    impl_->evict(device);
    return result;
}

usize FluidTextureCache::size() const noexcept { return impl_ ? impl_->entries.size() : 0u; }

u64 FluidTextureCache::gpu_bytes() const noexcept {
    u64 bytes = 0;
    if (impl_) {
        for (const auto& e : impl_->entries) bytes += e.bytes;
    }
    return bytes;
}

void FluidTextureCache::destroy(rhi::IRhiDevice& device) {
    if (!impl_) return;
    for (const auto& e : impl_->entries) {
        if (e.texture.texture.is_valid()) device.destroy_texture(e.texture.texture);
    }
    for (const auto& r : impl_->retired) device.destroy_texture(r.texture);
    impl_.reset(); // running bakes finish here
}

} // namespace yr::render
