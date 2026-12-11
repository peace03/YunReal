#pragma once

#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/core/source_path.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <span>
#include <vector>

namespace yr::pbr_test {

inline yr::f32 half_to_float(yr::u16 h) noexcept {
    const yr::u32 sign = static_cast<yr::u32>(h & 0x8000u) << 16u;
    yr::u32 exp = static_cast<yr::u32>((h >> 10u) & 0x1Fu);
    yr::u32 mant = static_cast<yr::u32>(h & 0x03FFu);
    yr::u32 bits = 0;

    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            exp = 127u - 14u;
            while ((mant & 0x0400u) == 0u) {
                mant <<= 1u;
                --exp;
            }
            mant &= 0x03FFu;
            bits = sign | (exp << 23u) | (mant << 13u);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + (127u - 15u)) << 23u) | (mant << 13u);
    }

    yr::f32 out = 0.0f;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

inline std::array<yr::f32, 16> to_array(const yr::Mat4& m) noexcept {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(yr::f32) * 16);
    return out;
}

inline std::filesystem::path locate_pbr_shaders() {
    auto cur = std::filesystem::current_path();
    for (int i = 0; i < 8; ++i) {
        if (std::filesystem::is_directory(cur / "shaders" / "pbr")) {
            return (cur / "shaders" / "pbr").lexically_normal();
        }
        if (cur.has_parent_path() && cur.parent_path() != cur) {
            cur = cur.parent_path();
        } else {
            break;
        }
    }
    const std::filesystem::path src_file = yr::source_path(__FILE__);
    auto p = src_file.parent_path();
    for (int i = 0; i < 8; ++i) {
        if (std::filesystem::is_directory(p / "shaders" / "pbr")) {
            return (p / "shaders" / "pbr").lexically_normal();
        }
        if (p.has_parent_path() && p.parent_path() != p) {
            p = p.parent_path();
        } else {
            break;
        }
    }
    return {};
}

struct UploadedMesh {
    yr::rhi::BufferHandle vb{};
    yr::rhi::BufferHandle ib{};
    yr::u32 index_count = 0;

    void destroy(yr::rhi::IRhiDevice& device) {
        if (ib.is_valid()) device.destroy_buffer(ib);
        if (vb.is_valid()) device.destroy_buffer(vb);
        ib = {};
        vb = {};
        index_count = 0;
    }
};

inline UploadedMesh upload_mesh(yr::rhi::IRhiDevice& device, const yr::asset::MeshAsset& mesh) {
    const auto vb_bytes = std::span<const yr::u8>(
        reinterpret_cast<const yr::u8*>(mesh.vertices.data()),
        mesh.vertices.size() * sizeof(yr::asset::Vertex));
    const auto ib_bytes = std::span<const yr::u8>(
        reinterpret_cast<const yr::u8*>(mesh.indices.data()),
        mesh.indices.size() * sizeof(yr::u32));

    auto vb = device.create_buffer({
        .size_bytes = vb_bytes.size(),
        .vertex_buffer = true,
        .debug_name = mesh.name + "_vb",
    });
    auto ib = device.create_buffer({
        .size_bytes = ib_bytes.size(),
        .index_buffer = true,
        .debug_name = mesh.name + "_ib",
    });
    REQUIRE(vb.has_value());
    REQUIRE(ib.has_value());
    REQUIRE(device.upload_buffer(*vb, vb_bytes).has_value());
    REQUIRE(device.upload_buffer(*ib, ib_bytes).has_value());

    return UploadedMesh{
        .vb = *vb,
        .ib = *ib,
        .index_count = static_cast<yr::u32>(mesh.indices.size()),
    };
}

inline yr::render::PbrCameraData make_test_camera(yr::u32 width, yr::u32 height) {
    const yr::Vec3 eye(0.0f, 1.35f, 4.0f);
    const yr::Vec3 target(0.0f, 0.7f, 0.0f);
    const yr::Vec3 up(0.0f, 1.0f, 0.0f);
    const yr::f32 near_p = 0.1f;
    const yr::f32 far_p = 100.0f;

    const yr::Mat4 view = glm::lookAtRH(eye, target, up);
    const yr::Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(48.0f),
        static_cast<yr::f32>(width) / static_cast<yr::f32>(height),
        near_p,
        far_p);
    const yr::Mat4 vp = proj * view;
    const yr::Mat4 inv_vp = glm::inverse(vp);

    return yr::render::PbrCameraData{
        .view_proj = to_array(vp),
        .inv_view_proj = to_array(inv_vp),
        .view = to_array(view),
        .proj = to_array(proj),
        .prev_view_proj = to_array(vp),
        .position = {eye.x, eye.y, eye.z},
        .near_plane = near_p,
        .far_plane = far_p,
        .width = width,
        .height = height,
        .jitter = {0.0f, 0.0f},
    };
}

inline std::array<yr::u8, 4> read_rgba8(const std::vector<yr::u8>& buf,
                                        yr::u32 width,
                                        yr::u32 x,
                                        yr::u32 y) noexcept {
    const size_t off = (static_cast<size_t>(y) * width + x) * 4u;
    return {buf[off], buf[off + 1], buf[off + 2], buf[off + 3]};
}

inline std::array<yr::f32, 4> read_rgba16f(const std::vector<yr::u8>& buf,
                                           yr::u32 width,
                                           yr::u32 x,
                                           yr::u32 y) noexcept {
    const size_t off = (static_cast<size_t>(y) * width + x) * 8u;
    std::array<yr::u16, 4> raw{};
    std::memcpy(raw.data(), buf.data() + off, 8u);
    return {
        half_to_float(raw[0]),
        half_to_float(raw[1]),
        half_to_float(raw[2]),
        half_to_float(raw[3]),
    };
}

inline std::array<yr::f32, 2> read_rg16f(const std::vector<yr::u8>& buf,
                                         yr::u32 width,
                                         yr::u32 x,
                                         yr::u32 y) noexcept {
    const size_t off = (static_cast<size_t>(y) * width + x) * 4u;
    std::array<yr::u16, 2> raw{};
    std::memcpy(raw.data(), buf.data() + off, 4u);
    return {half_to_float(raw[0]), half_to_float(raw[1])};
}

inline yr::f32 luminance(const std::array<yr::f32, 4>& c) noexcept {
    return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
}

struct GbufferTargetBundle {
    yr::render::PbrGbufferTargets targets{};
    yr::rhi::TextureHandle hdr_lit{};

    static GbufferTargetBundle create(yr::rhi::IRhiDevice& device,
                                      yr::u32 width,
                                      yr::u32 height,
                                      yr::rhi::Format gtao_format = yr::rhi::Format::R16_FLOAT) {
        GbufferTargetBundle b{};
        auto mk = [&](yr::rhi::Format fmt, bool rt, bool uav, const char* name) {
            auto r = device.create_texture({
                .width = width,
                .height = height,
                .format = fmt,
                .render_target = rt,
                .uav = uav,
                .debug_name = name,
            });
            REQUIRE(r.has_value());
            return *r;
        };
        b.targets.albedo = mk(yr::rhi::Format::RGBA8_UNORM, true, false, "test_gbuf_albedo");
        b.targets.normal = mk(yr::rhi::Format::RGBA16_FLOAT, true, false, "test_gbuf_normal");
        b.targets.roughness_metallic = mk(yr::rhi::Format::RGBA8_UNORM, true, false, "test_gbuf_rm");
        b.targets.velocity = mk(yr::rhi::Format::RG16_FLOAT, true, false, "test_gbuf_vel");
        b.targets.depth = mk(yr::rhi::Format::D32_FLOAT, true, false, "test_gbuf_depth");
        b.targets.gtao = mk(gtao_format, false, true, "test_gbuf_gtao");
        b.hdr_lit = mk(yr::rhi::Format::RGBA16_FLOAT, true, false, "test_hdr_lit");
        return b;
    }

    void destroy(yr::rhi::IRhiDevice& device) {
        device.destroy_texture(hdr_lit);
        device.destroy_texture(targets.gtao);
        device.destroy_texture(targets.depth);
        device.destroy_texture(targets.velocity);
        device.destroy_texture(targets.roughness_metallic);
        device.destroy_texture(targets.normal);
        device.destroy_texture(targets.albedo);
    }
};

} // namespace yr::pbr_test
