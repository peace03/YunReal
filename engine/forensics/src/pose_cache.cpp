// Item 205 (Phase D1-c): keyframe pose cache (pose_cache.hpp).
#include "yunreal/forensics/pose_cache.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::forensics {

namespace {

[[nodiscard]] u64 fnv(u64 h, const void* data, usize n) noexcept {
    const auto* b = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

} // namespace

PoseKey pose_key_from_matrix(const Mat4& m) noexcept {
    const Vec3 c0(m[0]);
    const Vec3 c1(m[1]);
    const Vec3 c2(m[2]);
    const f32 s = (glm::length(c0) + glm::length(c1) + glm::length(c2)) / 3.0f;
    const f32 inv = s > 1e-12f ? 1.0f / s : 1.0f;
    const Mat3 r(c0 * inv, c1 * inv, c2 * inv);
    return {.rotation = glm::normalize(glm::quat_cast(r)), .translation = Vec3(m[3]), .scale = s};
}

Mat4 pose_key_to_matrix(const PoseKey& k) noexcept {
    Mat4 m = glm::mat4_cast(k.rotation);
    m[0] *= k.scale;
    m[1] *= k.scale;
    m[2] *= k.scale;
    m[3] = Vec4(k.translation, 1.0f);
    return m;
}

PoseKey blend_pose_keys(const PoseKey& a, const PoseKey& b, f32 t) noexcept {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    Quat qb = b.rotation;
    if (glm::dot(a.rotation, qb) < 0.0f) qb = -qb;
    const Quat q(a.rotation.w + (qb.w - a.rotation.w) * t, a.rotation.x + (qb.x - a.rotation.x) * t,
                 a.rotation.y + (qb.y - a.rotation.y) * t, a.rotation.z + (qb.z - a.rotation.z) * t);
    return {.rotation = glm::normalize(q),
            .translation = a.translation + (b.translation - a.translation) * t,
            .scale = a.scale + (b.scale - a.scale) * t};
}

void PoseCache::reset(const PoseCacheDesc& desc) {
    desc_ = desc;
    desc_.record_hz = std::clamp(std::isfinite(desc.record_hz) ? desc.record_hz : 30.0f, 1.0f, 240.0f);
    desc_.duration_s = std::clamp(std::isfinite(desc.duration_s) ? desc.duration_s : 20.0f, 0.1f, 600.0f);
    capacity_ = static_cast<u32>(std::ceil(desc_.duration_s * desc_.record_hz)) + 1u;
    head_ = 0;
    count_ = 0;
    next_time_ = 0.0f;
    times_.assign(capacity_, 0.0f);
    tracks_.clear();
}

u32 PoseCache::track(u64 id, u32 joints) {
    if (const i32 t = find_track(id); t >= 0 && tracks_[static_cast<usize>(t)].joints == joints) {
        return static_cast<u32>(t);
    } else if (t >= 0) {
        tracks_.erase(tracks_.begin() + t); // joint count changed (other character): start over
    }
    Track tr{.id = id, .joints = joints};
    tr.keys.assign(static_cast<usize>(capacity_) * (1u + joints), PoseKey{});
    tracks_.push_back(std::move(tr));
    return static_cast<u32>(tracks_.size() - 1u);
}

i32 PoseCache::find_track(u64 id) const noexcept {
    for (usize i = 0; i < tracks_.size(); ++i) {
        if (tracks_[i].id == id) return static_cast<i32>(i);
    }
    return -1;
}

bool PoseCache::begin_key(f32 time) {
    if (capacity_ == 0 || !std::isfinite(time)) return false;
    if (count_ > 0 && time + 1e-6f < times_[slot_of(count_ - 1u)]) {
        count_ = 0; // time went backwards (scene reload): the old recording no longer applies
        head_ = 0;
        for (Track& t : tracks_) t.fresh = true;
    }
    if (count_ > 0 && time + 1e-6f < next_time_) return false;
    const u32 prev = count_ > 0 ? slot_of(count_ - 1u) : 0u;
    if (count_ < capacity_) {
        ++count_;
    } else {
        head_ = (head_ + 1u) % capacity_;
    }
    const u32 slot = slot_of(count_ - 1u);
    times_[slot] = time;
    if (count_ > 1u) {
        for (Track& t : tracks_) { // hold the previous pose until this key records the track
            const usize stride = 1u + t.joints;
            std::copy_n(t.keys.begin() + static_cast<std::ptrdiff_t>(prev * stride), stride,
                        t.keys.begin() + static_cast<std::ptrdiff_t>(slot * stride));
        }
    }
    next_time_ = time + 1.0f / desc_.record_hz;
    return true;
}

void PoseCache::record(u32 track, const Mat4& root, std::span<const Mat4> palette) {
    if (count_ == 0 || track >= tracks_.size()) return;
    Track& t = tracks_[track];
    const usize stride = 1u + t.joints;
    const u32 slot = slot_of(count_ - 1u);
    PoseKey* dst = t.keys.data() + slot * stride;
    dst[0] = pose_key_from_matrix(root);
    const usize n = (std::min)(static_cast<usize>(t.joints), palette.size());
    for (usize j = 0; j < n; ++j) dst[1 + j] = pose_key_from_matrix(palette[j]);
    if (t.fresh) { // first record of a track created after recording started: hold it backwards
        t.fresh = false;
        for (u32 o = 0; o + 1u < count_; ++o) std::copy_n(dst, stride, t.keys.data() + slot_of(o) * stride);
    }
}

void PoseCache::locate(f32 time, u32& a, u32& b, f32& w) const noexcept {
    a = b = 0;
    w = 0.0f;
    if (count_ <= 1u || !(time > times_[slot_of(0)])) return;
    const u32 last = count_ - 1u;
    if (time >= times_[slot_of(last)]) {
        a = b = last;
        return;
    }
    u32 lo = 0, hi = last; // times_[lo] <= time < times_[hi]
    while (hi - lo > 1u) {
        const u32 mid = (lo + hi) / 2u;
        if (times_[slot_of(mid)] <= time) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    a = lo;
    b = hi;
    const f32 ta = times_[slot_of(lo)];
    const f32 tb = times_[slot_of(hi)];
    w = tb > ta ? (time - ta) / (tb - ta) : 0.0f;
}

bool PoseCache::sample(u32 track, f32 time, Mat4& root_out, std::span<Mat4> palette_out) const {
    if (count_ == 0 || track >= tracks_.size()) return false;
    const Track& t = tracks_[track];
    const usize stride = 1u + t.joints;
    u32 a = 0, b = 0;
    f32 w = 0.0f;
    locate(time, a, b, w);
    const PoseKey* ka = t.keys.data() + slot_of(a) * stride;
    const PoseKey* kb = t.keys.data() + slot_of(b) * stride;
    root_out = pose_key_to_matrix(blend_pose_keys(ka[0], kb[0], w));
    const usize n = (std::min)(static_cast<usize>(t.joints), palette_out.size());
    for (usize j = 0; j < n; ++j) palette_out[j] = pose_key_to_matrix(blend_pose_keys(ka[1 + j], kb[1 + j], w));
    return true;
}

u64 PoseCache::state_hash(f32 time) const {
    u64 h = 0xcbf29ce484222325ull;
    std::vector<Mat4> palette;
    for (u32 i = 0; i < tracks_.size(); ++i) {
        Mat4 root(1.0f);
        palette.resize(tracks_[i].joints);
        if (!sample(i, time, root, palette)) continue;
        h = fnv(h, &tracks_[i].id, sizeof(u64));
        h = fnv(h, &root, sizeof(root));
        if (!palette.empty()) h = fnv(h, palette.data(), palette.size() * sizeof(Mat4));
    }
    return h;
}

PoseCacheStats PoseCache::stats() const noexcept {
    PoseCacheStats s{.keyframes = count_, .capacity = capacity_, .tracks = static_cast<u32>(tracks_.size())};
    s.bytes = times_.size() * sizeof(f32);
    for (const Track& t : tracks_) {
        s.joints += t.joints;
        s.bytes += t.keys.size() * sizeof(PoseKey);
    }
    if (count_ > 0) {
        s.first_time = times_[slot_of(0)];
        s.last_time = times_[slot_of(count_ - 1u)];
    }
    return s;
}

} // namespace yr::forensics
