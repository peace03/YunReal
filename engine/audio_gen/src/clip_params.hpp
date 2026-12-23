#pragma once

// Phase G3-b: "<name>?k=v&k=v" parameters of generated clips.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <string>
#include <string_view>

namespace yr::audio_gen::detail2 {

/// Hands every pair to `set` (false = unknown key) and returns the name.
[[nodiscard]] inline Result<std::string> parse_clip(std::string_view clip, const std::function<bool(std::string_view, f64)>& set) {
    const usize q = clip.find('?');
    std::string_view rest = q == std::string_view::npos ? std::string_view{} : clip.substr(q + 1);
    while (!rest.empty()) {
        const usize amp = rest.find('&');
        const std::string_view kv = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        const usize eq = kv.find('=');
        f64 value = 0.0;
        if (eq != std::string_view::npos) {
            const std::string_view v = kv.substr(eq + 1);
            const auto r = std::from_chars(v.data(), v.data() + v.size(), value);
            if (r.ec == std::errc{} && r.ptr == v.data() + v.size() && std::isfinite(value) && set(kv.substr(0, eq), value)) continue;
        }
        return make_error(ErrorCode::InvalidArgument, "Unknown or invalid clip parameter.", std::string(kv));
    }
    return std::string(clip.substr(0, q));
}

[[nodiscard]] inline u64 to_seed(f64 v) { return static_cast<u64>(std::clamp(v, 0.0, 9.0e15)); }

} // namespace yr::audio_gen::detail2
