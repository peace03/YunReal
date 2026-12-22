// Item 221 (Phase F2-a): facial clip JSON, validation, dense-frame key reduction and sampling.

#include "yunreal/facial/facial_clip.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

template <>
struct glz::meta<yr::facial::FacialKey> {
    using T = yr::facial::FacialKey;
    static constexpr auto value = glz::array(&T::t, &T::v); // compact [t, v]
};

namespace yr::facial {

namespace {

constexpr glz::opts kStrict{.error_on_unknown_keys = true};

[[nodiscard]] f32 quantize(f32 v, f32 step) { return std::round(v / step) * step; }

} // namespace

Result<void> validate_clip(const FacialClip& clip) {
    if (!std::isfinite(clip.duration_s) || clip.duration_s < 0.0f) return make_error(ErrorCode::InvalidArgument, "Facial clip duration must be finite and >= 0.");
    if (clip.interp != "linear" && clip.interp != "cubic") return make_error(ErrorCode::InvalidArgument, "Facial clip interp must be linear | cubic.", clip.interp);
    std::array<bool, kArkitCount> seen{};
    for (const FacialTrack& t : clip.tracks) {
        const auto idx = arkit_index(t.channel);
        if (!idx) return make_error(ErrorCode::InvalidArgument, "Unknown ARKit channel.", t.channel);
        if (seen[*idx]) return make_error(ErrorCode::InvalidArgument, "Duplicate facial track.", t.channel);
        seen[*idx] = true;
        for (usize k = 0; k < t.keys.size(); ++k) {
            const FacialKey& key = t.keys[k];
            if (!std::isfinite(key.t) || !std::isfinite(key.v)) return make_error(ErrorCode::InvalidArgument, "Non-finite facial key.", t.channel);
            if (k > 0 && key.t <= t.keys[k - 1].t) return make_error(ErrorCode::InvalidArgument, "Facial keys must be strictly increasing in time.", t.channel);
            if (key.t > clip.duration_s + 1e-3f) return make_error(ErrorCode::InvalidArgument, "Facial key after the clip duration.", t.channel);
        }
    }
    return {};
}

Result<FacialClip> parse_clip(std::string_view json) {
    FacialClip clip;
    if (auto ec = glz::read<kStrict>(clip, json); ec) {
        return make_error(ErrorCode::ParseError, "Facial clip JSON parse failed.", glz::format_error(ec, json));
    }
    if (auto r = validate_clip(clip); !r) return std::unexpected(r.error());
    return clip;
}

Result<FacialClip> load_clip(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot open facial clip.", path.generic_string());
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_clip(ss.str());
}

Result<std::string> clip_to_json(const FacialClip& clip) {
    if (auto r = validate_clip(clip); !r) return std::unexpected(r.error());
    std::string out;
    if (glz::write_json(clip, out)) return make_error(ErrorCode::ParseError, "Failed to serialize facial clip.");
    return out;
}

Result<void> save_clip(const FacialClip& clip, const std::filesystem::path& path) {
    auto json = clip_to_json(clip);
    if (!json) return std::unexpected(json.error());
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::IoError, "Cannot write facial clip.", path.generic_string());
    f << *json;
    return {};
}

FacialClip clip_from_frames(std::span<const ArkitWeights> frames, f32 fps, f32 tolerance, f32 min_value) {
    FacialClip clip;
    clip.fps = fps;
    clip.duration_s = frames.empty() ? 0.0f : static_cast<f32>(frames.size() - 1) / fps;
    const usize n = frames.size();
    for (u32 c = 0; c < kArkitCount; ++c) {
        f32 peak = 0.0f;
        for (const ArkitWeights& f : frames) peak = std::max(peak, std::abs(f[c]));
        if (peak < min_value || n == 0) continue;
        FacialTrack track{.channel = std::string(kArkitNames[c])};
        // Greedy: extend the segment from the last kept key while every skipped sample stays within
        // tolerance of the line to the candidate end.
        usize start = 0;
        auto value = [&](usize i) { return quantize(frames[i][c], 0.001f); };
        track.keys.push_back({0.0f, value(0)});
        while (start + 1 < n) {
            usize end = start + 1;
            for (usize cand = start + 2; cand < n; ++cand) {
                bool ok = true;
                const f32 v0 = value(start), v1 = value(cand);
                for (usize k = start + 1; k < cand && ok; ++k) {
                    const f32 a = static_cast<f32>(k - start) / static_cast<f32>(cand - start);
                    ok = std::abs(v0 + (v1 - v0) * a - value(k)) <= tolerance;
                }
                if (!ok) break;
                end = cand;
            }
            track.keys.push_back({quantize(static_cast<f32>(end) / fps, 1e-4f), value(end)});
            start = end;
        }
        clip.tracks.push_back(std::move(track));
    }
    return clip;
}

ClipSampler::ClipSampler(const FacialClip* clip) : clip_(clip) {
    track_.fill(-1);
    cursor_.fill(0);
    if (!clip) return;
    cubic_ = clip->interp == "cubic";
    for (usize t = 0; t < clip->tracks.size(); ++t) {
        if (const auto idx = arkit_index(clip->tracks[t].channel)) track_[*idx] = static_cast<i32>(t);
    }
}

void ClipSampler::sample(f32 t, ArkitWeights& out) {
    out.fill(0.0f);
    if (!clip_) return;
    for (u32 c = 0; c < kArkitCount; ++c) {
        if (track_[c] < 0) continue;
        const std::vector<FacialKey>& k = clip_->tracks[static_cast<usize>(track_[c])].keys;
        if (k.empty()) continue;
        if (t <= k.front().t) {
            out[c] = k.front().v;
            cursor_[c] = 0;
            continue;
        }
        if (t >= k.back().t) {
            out[c] = k.back().v;
            continue;
        }
        u32& i = cursor_[c];
        if (i >= k.size() - 1 || k[i].t > t) i = 0; // jumped backwards: rescan
        while (i + 1 < k.size() && k[i + 1].t <= t) ++i;
        const FacialKey& a = k[i];
        const FacialKey& b = k[i + 1];
        const f32 u = (t - a.t) / (b.t - a.t);
        if (!cubic_) {
            out[c] = a.v + (b.v - a.v) * u;
            continue;
        }
        // Catmull-Rom on non-uniform keys (tangents from neighbour slopes), clamped to [0, 1].
        const f32 dt = b.t - a.t;
        const f32 m0 = i > 0 ? (b.v - k[i - 1].v) / (b.t - k[i - 1].t) * dt : (b.v - a.v);
        const f32 m1 = i + 2 < k.size() ? (k[i + 2].v - a.v) / (k[i + 2].t - a.t) * dt : (b.v - a.v);
        const f32 u2 = u * u, u3 = u2 * u;
        const f32 v = (2 * u3 - 3 * u2 + 1) * a.v + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * b.v + (u3 - u2) * m1;
        out[c] = std::clamp(v, std::min(0.0f, std::min(a.v, b.v)), std::max(1.0f, std::max(a.v, b.v)));
    }
}

} // namespace yr::facial
