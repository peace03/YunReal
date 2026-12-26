// Phase K: see dolly.hpp.
#include "yunreal/camera/dolly.hpp"

#include <algorithm>
#include <cmath>

namespace yr::camera {

DollyTrack::DollyTrack(std::span<const Vec3> points, bool closed) : closed_(closed && points.size() > 2) {
    const usize n = points.size();
    if (n < 2) return;
    const usize segments = closed_ ? n : n - 1;
    const auto at = [&](std::ptrdiff_t i) -> Vec3 {
        const auto m = static_cast<std::ptrdiff_t>(n);
        if (closed_) return points[static_cast<usize>((i % m + m) % m)];
        if (i < 0) return points[0] * 2.0f - points[1]; // end tangents mirror the neighbouring point
        if (i >= m) return points[n - 1] * 2.0f - points[n - 2];
        return points[static_cast<usize>(i)];
    };
    samples_.reserve(segments * kSubdivisions + 1);
    samples_.push_back(points[0]);
    for (usize s = 0; s < segments; ++s) {
        const auto i = static_cast<std::ptrdiff_t>(s);
        const Vec3 p0 = at(i - 1), p1 = at(i), p2 = at(i + 1), p3 = at(i + 2);
        for (u32 k = 1; k <= kSubdivisions; ++k) {
            const f32 u = static_cast<f32>(k) / static_cast<f32>(kSubdivisions);
            samples_.push_back(0.5f * (2.0f * p1 + (p2 - p0) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * (u * u) +
                                       (3.0f * p1 - p0 - 3.0f * p2 + p3) * (u * u * u)));
        }
    }
    lengths_.assign(samples_.size(), 0.0f);
    for (usize i = 1; i < samples_.size(); ++i) {
        lengths_[i] = lengths_[i - 1] + glm::length(samples_[i] - samples_[i - 1]);
    }
    length_ = lengths_.back();
}

f32 DollyTrack::normalize(f32 s) const noexcept {
    if (empty() || !std::isfinite(s)) return 0.0f;
    if (!closed_) return std::clamp(s, 0.0f, length_);
    s = std::fmod(s, length_);
    return s < 0.0f ? s + length_ : s;
}

f32 DollyTrack::delta(f32 a, f32 b) const noexcept {
    const f32 d = b - a;
    return closed_ ? std::remainder(d, length_) : d;
}

Vec3 DollyTrack::position(f32 s) const noexcept {
    if (empty()) return samples_.empty() ? Vec3(0.0f) : samples_[0];
    s = normalize(s);
    const auto it = std::ranges::upper_bound(lengths_, s);
    const usize b = std::clamp<usize>(static_cast<usize>(it - lengths_.begin()), 1, samples_.size() - 1);
    const f32 span = lengths_[b] - lengths_[b - 1];
    const f32 u = span > 0.0f ? (s - lengths_[b - 1]) / span : 0.0f;
    return samples_[b - 1] + (samples_[b] - samples_[b - 1]) * u;
}

f32 DollyTrack::closest(const Vec3& target, f32 near_s, f32 hysteresis_m) const noexcept {
    if (empty()) return 0.0f;
    // One pass over the table: exact on the polyline, so there is no local minimum to get stuck in.
    f32 best_d = 1.0e30f;
    f32 best_s = 0.0f;
    f32 local_d = 1.0e30f;
    f32 local_s = 0.0f;
    const f32 window = std::max(0.1f * length_, 1.0f);
    for (usize i = 1; i < samples_.size(); ++i) {
        const Vec3 a = samples_[i - 1];
        const Vec3 ab = samples_[i] - a;
        const f32 len2 = glm::dot(ab, ab);
        const f32 u = len2 > 0.0f ? std::clamp(glm::dot(target - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
        const f32 d = glm::length(a + ab * u - target);
        const f32 s = lengths_[i - 1] + (lengths_[i] - lengths_[i - 1]) * u;
        if (d < best_d) {
            best_d = d;
            best_s = s;
        }
        if (near_s >= 0.0f && std::abs(delta(near_s, s)) <= window && d < local_d) {
            local_d = d;
            local_s = s;
        }
    }
    return local_d <= best_d + std::max(hysteresis_m, 0.0f) ? local_s : best_s;
}

} // namespace yr::camera
