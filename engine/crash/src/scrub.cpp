#include "yunreal/crash/crash.hpp"

#include <cstdlib>
#include <vector>

namespace yr::crash {
namespace {

std::string env_value(const char* name) {
    char* value = nullptr;
    std::size_t len = 0;
    std::string out;
    if (_dupenv_s(&value, &len, name) == 0 && value != nullptr) out = value;
    std::free(value);
    return out;
}

char lower(char c) noexcept { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

/// Replaces `needle` (ASCII case-insensitive), `stride` 1 = bytes, 2 = UTF-16LE (ASCII names).
void blank(std::string& data, std::string_view needle, std::size_t stride) {
    const std::size_t span = needle.size() * stride;
    if (needle.empty() || data.size() < span) return;
    for (std::size_t i = 0; i + span <= data.size(); ++i) {
        std::size_t k = 0;
        while (k < needle.size() && lower(data[i + k * stride]) == lower(needle[k]) &&
               (stride == 1 || data[i + k * stride + 1] == '\0')) {
            ++k;
        }
        if (k == needle.size()) {
            for (std::size_t j = 0; j < needle.size(); ++j) data[i + j * stride] = '_';
            i += span - 1;
        }
    }
}

} // namespace

void scrub(std::string& data) {
    // Names under 3 characters would blank unrelated bytes all over a dump.
    // shortcut: non-ASCII account names are matched as UTF-8/ANSI bytes only, not as UTF-16.
    static const std::vector<std::string> names = [] {
        std::vector<std::string> out;
        for (const char* key : {"USERNAME", "COMPUTERNAME", "USERDOMAIN"}) {
            if (std::string v = env_value(key); v.size() >= 3) out.push_back(std::move(v));
        }
        return out;
    }();
    for (const auto& name : names) {
        blank(data, name, 1);
        blank(data, name, 2);
    }
}

} // namespace yr::crash
