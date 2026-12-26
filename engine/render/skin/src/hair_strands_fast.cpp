// Phase J-3b: what render::HairStrands adds for grooms that ask for cheaper drawing: the dual scattering table, the
// opacity map per light and the shading pipeline that reads both (hair_light.slang, HAIR_FAST).
#include "hair_strands_gpu.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render {

using namespace hair_detail;

namespace {

struct FibreLoss {
    f32 forward = 0.0f, back = 0.0f;
};

/// Shares of the light one fibre sends on and back, for the lobes of fibre_scatter (hair_common.slang): R keeps
/// 29 % of its azimuthal range forwards, half of TT spreads evenly in the medulla, TRT returns.
[[nodiscard]] FibreLoss fibre_loss(f32 sin_theta, f32 reflectance) {
    const f32 root_sigma = std::log((std::max)(reflectance, 1e-4f)) / 5.888f, sigma = root_sigma * root_sigma;
    const f32 cos_theta = std::sqrt((std::max)(1.0f - sin_theta * sin_theta, 1e-4f));
    const f32 fresnel = 0.0465f + 0.0335f + 0.92f * std::pow(1.0f - cos_theta, 5.0f); // mean over the fibre's width
    const f32 through = std::exp(-sigma * 1.6f / (std::max)(cos_theta, 0.3f));
    const f32 tt = (1.0f - fresnel) * (1.0f - fresnel) * through, trt = tt * fresnel * through;
    return {.forward = 0.293f * fresnel + 0.75f * tt, .back = 0.707f * fresnel + 0.25f * tt + trt};
}

/// Light that turned back once or three times inside the mass of hair (Zinke et al. 2008, eq. 13 .. 16).
[[nodiscard]] f32 mass_back(const FibreLoss& l) {
    const f32 a2 = l.forward * l.forward, rest = (std::max)(1.0f - a2, 0.05f);
    return l.back * a2 / rest + l.back * l.back * l.back * a2 / (rest * rest * rest) + l.back;
}

} // namespace

std::vector<u8> hair_scatter_lut() {
    std::vector<u8> out(usize{kHairLutSize} * kHairLutSize * 4u, 255u);
    const auto pack = [](f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (u32 y = 0; y < kHairLutSize; ++y) {
        const f32 root = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(kHairLutSize);
        const f32 facing = mass_back(fibre_loss(0.0f, root * root));
        for (u32 x = 0; x < kHairLutSize; ++x) {
            const f32 sin_theta = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(kHairLutSize);
            const FibreLoss l = fibre_loss(sin_theta, root * root);
            u8* t = out.data() + (usize{y} * kHairLutSize + x) * 4u;
            t[0] = pack(-std::log((std::max)(l.forward, 1e-3f)) / 4.0f);
            t[1] = pack(0.5f * std::sqrt(1.0f - sin_theta * sin_theta) * mass_back(l) / facing);
            t[2] = 0u;
        }
    }
    return out;
}

Result<void> HairStrands::Impl::create_fast(rhi::IRhiDevice& device) {
    if (fast_shade_pipe.is_valid()) return {};
    auto opacity = compile(device, "hair_light.slang", "cs_opacity", rhi::ShaderStage::Compute);
    if (!opacity) return std::unexpected(opacity.error());
    auto shade = compile(device, "hair_light.slang", "cs_shade", rhi::ShaderStage::Compute, "HAIR_FAST");
    if (!shade) return std::unexpected(shade.error());
    using K = rhi::BindingKind;
    using B = rhi::ResourceBindingDesc;
    const B cbv{.binding = 0, .kind = K::ConstantBuffer};
    const auto srv = [](u32 b) { return B{.binding = b, .kind = K::StorageBufferSrv}; };
    const auto uav = [](u32 b) { return B{.binding = b, .kind = K::StorageBufferUav}; };
    const auto tex = [](u32 b) { return B{.binding = b, .is_texture = true, .kind = K::TextureSrv}; };
    const auto smp = [](u32 b) { return B{.binding = b, .kind = K::Sampler}; };
    if (!opacity_pipe.is_valid()) {
        auto p = device.create_compute_pipeline({.compute_shader = *opacity, .bindings = {cbv, srv(3), uav(15)}, .debug_name = "hair_opacity"});
        if (!p) return std::unexpected(p.error());
        opacity_pipe = *p;
    }
    if (!scatter_lut.is_valid()) {
        auto t = device.create_texture({.width = kHairLutSize, .height = kHairLutSize, .format = rhi::Format::RGBA8_UNORM, .debug_name = "hair_scatter_lut"});
        if (!t) return std::unexpected(t.error());
        scatter_lut = *t;
        if (auto r = device.upload_texture(scatter_lut, hair_scatter_lut()); !r) return r;
    }
    auto p = device.create_compute_pipeline(
        {.compute_shader = *shade,
         .bindings = {cbv, srv(1), srv(2), srv(3), srv(4), srv(6), uav(7), srv(8), tex(9), tex(10), tex(11), smp(12), smp(13), tex(14)},
         .debug_name = "hair_shade_fast"});
    if (!p) return std::unexpected(p.error());
    fast_shade_pipe = *p;
    return {};
}

} // namespace yr::render
