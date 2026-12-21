#pragma once
// Item 212 (Phase E2): tiny CPU rasterizer for garment comparison shots (z-buffer, Lambert, PPM).
// Test-only: writes `<dir>/<name>.ppm` (docs/experiments/phase_e2/tools/e2_shots.py makes the sheets).

#include "yunreal/core/types.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace e2shots {

using namespace yr;

struct Image {
    u32 w = 0, h = 0;
    std::vector<f32> depth;
    std::vector<u8> rgb;
    Mat4 view_proj{1.0f};
    Vec3 light{0.0f};

    Image(u32 width, u32 height, const Vec3& eye, const Vec3& at) : w(width), h(height) {
        depth.assign(static_cast<usize>(w) * h, 1e30f);
        rgb.assign(static_cast<usize>(w) * h * 3, 0);
        for (u32 y = 0; y < h; ++y) {
            for (u32 x = 0; x < w; ++x) { // vertical gradient background
                const u8 g = static_cast<u8>(60 + 50 * y / h);
                u8* p = &rgb[(static_cast<usize>(y) * w + x) * 3];
                p[0] = g;
                p[1] = g;
                p[2] = static_cast<u8>(g + 12);
            }
        }
        view_proj = glm::perspective(glm::radians(32.0f), static_cast<f32>(w) / static_cast<f32>(h), 0.1f, 20.0f) *
                    glm::lookAt(eye, at, Vec3(0.0f, 1.0f, 0.0f));
        light = glm::normalize(eye - at + Vec3(0.6f, 1.2f, 0.3f));
    }

    void triangle(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& color, bool two_sided = true) {
        Vec3 n = glm::cross(b - a, c - a);
        const f32 nl = glm::length(n);
        if (nl < 1e-12f) return;
        n /= nl;
        f32 lam = glm::dot(n, light);
        if (two_sided) lam = std::abs(lam);
        const Vec3 col = color * (0.25f + 0.75f * std::max(lam, 0.0f));
        Vec3 s[3];
        const Vec3 src[3] = {a, b, c};
        for (int i = 0; i < 3; ++i) {
            const Vec4 p = view_proj * Vec4(src[i], 1.0f);
            if (p.w <= 0.01f) return;
            s[i] = Vec3((p.x / p.w * 0.5f + 0.5f) * static_cast<f32>(w), (0.5f - p.y / p.w * 0.5f) * static_cast<f32>(h), p.w);
        }
        const f32 area = (s[1].x - s[0].x) * (s[2].y - s[0].y) - (s[2].x - s[0].x) * (s[1].y - s[0].y);
        if (std::abs(area) < 1e-9f) return;
        const i32 x0 = std::max(0, static_cast<i32>(std::floor(std::min({s[0].x, s[1].x, s[2].x}))));
        const i32 x1 = std::min(static_cast<i32>(w) - 1, static_cast<i32>(std::ceil(std::max({s[0].x, s[1].x, s[2].x}))));
        const i32 y0 = std::max(0, static_cast<i32>(std::floor(std::min({s[0].y, s[1].y, s[2].y}))));
        const i32 y1 = std::min(static_cast<i32>(h) - 1, static_cast<i32>(std::ceil(std::max({s[0].y, s[1].y, s[2].y}))));
        for (i32 y = y0; y <= y1; ++y) {
            for (i32 x = x0; x <= x1; ++x) {
                const f32 px = static_cast<f32>(x) + 0.5f, py = static_cast<f32>(y) + 0.5f;
                const f32 w0 = ((s[1].x - px) * (s[2].y - py) - (s[2].x - px) * (s[1].y - py)) / area;
                const f32 w1 = ((s[2].x - px) * (s[0].y - py) - (s[0].x - px) * (s[2].y - py)) / area;
                const f32 w2 = 1.0f - w0 - w1;
                if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
                const f32 z = w0 * s[0].z + w1 * s[1].z + w2 * s[2].z;
                const usize i = static_cast<usize>(y) * w + static_cast<usize>(x);
                if (z >= depth[i]) continue;
                depth[i] = z;
                for (int k = 0; k < 3; ++k) rgb[i * 3 + static_cast<usize>(k)] = static_cast<u8>(std::clamp(col[k], 0.0f, 1.0f) * 255.0f);
            }
        }
    }

    void mesh(std::span<const Vec3> pos, std::span<const u32> idx, const Vec3& color, const Mat4& world) {
        for (usize t = 0; t + 2 < idx.size(); t += 3) {
            triangle(Vec3(world * Vec4(pos[idx[t]], 1.0f)), Vec3(world * Vec4(pos[idx[t + 1]], 1.0f)),
                     Vec3(world * Vec4(pos[idx[t + 2]], 1.0f)), color);
        }
    }

    void point(const Vec3& p, const Vec3& color, i32 r = 2) {
        const Vec4 q = view_proj * Vec4(p, 1.0f);
        if (q.w <= 0.01f) return;
        const i32 cx = static_cast<i32>((q.x / q.w * 0.5f + 0.5f) * static_cast<f32>(w));
        const i32 cy = static_cast<i32>((0.5f - q.y / q.w * 0.5f) * static_cast<f32>(h));
        for (i32 y = cy - r; y <= cy + r; ++y) {
            for (i32 x = cx - r; x <= cx + r; ++x) {
                if (x < 0 || y < 0 || x >= static_cast<i32>(w) || y >= static_cast<i32>(h)) continue;
                u8* p8 = &rgb[(static_cast<usize>(y) * w + static_cast<usize>(x)) * 3];
                for (int k = 0; k < 3; ++k) p8[k] = static_cast<u8>(color[k] * 255.0f);
            }
        }
    }

    [[nodiscard]] bool write(const std::string& path) const {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        std::fprintf(f, "P6\n%u %u\n255\n", w, h);
        std::fwrite(rgb.data(), 1, rgb.size(), f);
        std::fclose(f);
        return true;
    }
};

} // namespace e2shots
