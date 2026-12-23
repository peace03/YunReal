#include "yunreal/prefab/prefab_types.hpp"

#include <array>
#include <cstdio>
#include <string>
#include <string_view>

namespace yr::prefab {

namespace {

[[nodiscard]] constexpr u64 splitmix64_mix(u64 x) noexcept {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30u)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27u)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31u);
}

[[nodiscard]] constexpr u64 fnv1a_64(u64 basis, std::string_view text) noexcept {
    u64 h = basis;
    for (const char ch : text) {
        h ^= static_cast<u64>(static_cast<unsigned char>(ch));
        h *= 0x00000100000001B3ull;
    }
    return h;
}

} // namespace

StableGuid make_stable_guid(std::string_view domain, std::string_view key) noexcept {
    constexpr u64 kBasisHi = 0xCBF29CE484222325ull;
    constexpr u64 kBasisLo = 0xAF63DC4C8601EC8Cull;

    u64 h1 = fnv1a_64(kBasisHi, domain);
    h1 = fnv1a_64(h1 ^ 0xFFull, key);
    u64 h2 = fnv1a_64(kBasisLo, key);
    h2 = fnv1a_64(h2 ^ 0xA5ull, domain);

    StableGuid out{
        .hi = splitmix64_mix(h1),
        .lo = splitmix64_mix(h2 ^ (h1 >> 17u)),
    };
    if (!out.is_valid()) {
        out.lo = 1u;
    }
    return out;
}

std::string format_guid_hex(const StableGuid& guid) {
    std::array<char, 33> buf{};
    std::snprintf(buf.data(), buf.size(), "%016llx%016llx",
                  static_cast<unsigned long long>(guid.hi),
                  static_cast<unsigned long long>(guid.lo));
    return std::string(buf.data(), 32u);
}

std::string make_prefab_guid(std::string_view canonical_name) {
    return "pf_" + format_guid_hex(make_stable_guid("yr.prefab.asset", canonical_name));
}

std::string derive_stable_entity_id(std::string_view root_entity_id,
                                    std::string_view target_node_path) {
    if (target_node_path.empty()) {
        return std::string(root_entity_id);
    }
    std::string out(root_entity_id);
    out.append("__");
    for (const char ch : target_node_path) {
        if (ch == '/') {
            out.append("__");
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

StableGuid derive_stable_entity_guid(std::string_view instance_guid,
                                     std::string_view target_node_path) noexcept {
    std::string combined;
    combined.reserve(instance_guid.size() + 1u + target_node_path.size());
    combined.append(instance_guid);
    combined.push_back('|');
    combined.append(target_node_path);
    return make_stable_guid("yr.prefab.entity", combined);
}

} // namespace yr::prefab
