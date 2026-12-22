// Item 229 (Phase F3-A): SubsystemInspector registry, validation, parsing/formatting, and JSON helpers.

#include "yunreal/inspector/subsystem_inspector.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cctype>
#include <format>
#include <iomanip>
#include <sstream>

namespace yr::inspector {

namespace {

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

[[nodiscard]] bool icontains(std::string_view haystack, std::string_view needle_lower) {
    if (needle_lower.empty()) return true;
    return to_lower_ascii(haystack).find(needle_lower) != std::string::npos;
}

[[nodiscard]] std::string_view trim(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

[[nodiscard]] Result<void> validate_against_meta(const PropertyEntry& prop, std::string_view value) {
    if (!prop.writable) {
        return make_error(ErrorCode::InvalidArgument,
                          "inspector: property '" + prop.key + "' is read-only.");
    }
    if (!prop.enum_values.empty()) {
        const auto it = std::ranges::find(prop.enum_values, value);
        if (it == prop.enum_values.end()) {
            return make_error(ErrorCode::InvalidArgument,
                              "inspector: value '" + std::string(value) + "' is not in allowed enum set for '" +
                                  prop.key + "'.");
        }
    }
    if (prop.type == "bool") {
        auto r = parse_bool(value);
        if (!r) return std::unexpected(r.error());
    } else if (prop.type == "int") {
        auto r = parse_i64(value);
        if (!r) return std::unexpected(r.error());
        if (prop.min_value && static_cast<f64>(*r) < *prop.min_value) {
            return make_error(ErrorCode::InvalidArgument, "inspector: value below minimum for '" + prop.key + "'.");
        }
        if (prop.max_value && static_cast<f64>(*r) > *prop.max_value) {
            return make_error(ErrorCode::InvalidArgument, "inspector: value above maximum for '" + prop.key + "'.");
        }
    } else if (prop.type == "float") {
        auto r = parse_f64(value);
        if (!r) return std::unexpected(r.error());
        if (prop.min_value && *r < *prop.min_value) {
            return make_error(ErrorCode::InvalidArgument, "inspector: value below minimum for '" + prop.key + "'.");
        }
        if (prop.max_value && *r > *prop.max_value) {
            return make_error(ErrorCode::InvalidArgument, "inspector: value above maximum for '" + prop.key + "'.");
        }
    } else if (prop.type == "vec3") {
        auto r = parse_vec3(value);
        if (!r) return std::unexpected(r.error());
    }
    return {};
}

} // namespace

void SubsystemInspector::register_adapter(std::unique_ptr<ISubsystemAdapter> adapter) {
    if (!adapter) return;
    const std::string_view aid = adapter->id();
    for (auto& existing : adapters_) {
        if (existing->id() == aid) {
            existing = std::move(adapter);
            return;
        }
    }
    adapters_.push_back(std::move(adapter));
}

bool SubsystemInspector::unregister_adapter(std::string_view id) {
    const auto it = std::ranges::find_if(adapters_, [&](const auto& a) { return a->id() == id; });
    if (it == adapters_.end()) return false;
    adapters_.erase(it);
    return true;
}

void SubsystemInspector::clear() noexcept {
    adapters_.clear();
}

ISubsystemAdapter* SubsystemInspector::find_adapter(std::string_view id) const noexcept {
    for (const auto& a : adapters_) {
        if (a->id() == id) return a.get();
    }
    return nullptr;
}

std::vector<SubsystemInfo> SubsystemInspector::list_subsystems(std::string_view category) const {
    std::vector<SubsystemInfo> out;
    if (!enabled_) return out;
    const std::string cat_l = to_lower_ascii(category);
    out.reserve(adapters_.size());
    for (const auto& a : adapters_) {
        SubsystemInfo info = a->info();
        if (!cat_l.empty() && to_lower_ascii(info.category) != cat_l) continue;
        out.push_back(std::move(info));
    }
    return out;
}

InspectorSnapshot SubsystemInspector::take_snapshot(const SnapshotFilter& filter) {
    InspectorSnapshot snap{};
    snap.enabled = enabled_;
    if (!enabled_) return snap;

    const auto t0 = std::chrono::steady_clock::now();
    const std::string cat_l = to_lower_ascii(filter.category);
    const std::string search_l = to_lower_ascii(filter.search);

    for (const auto& a : adapters_) {
        if (!filter.subsystem.empty() && a->id() != filter.subsystem) continue;
        SubsystemSnapshot sub = a->snapshot();
        if (!cat_l.empty() && to_lower_ascii(sub.category) != cat_l) continue;
        if (filter.only_active && !sub.active) continue;

        const bool sub_matches = search_l.empty() || icontains(sub.id, search_l) ||
                                 icontains(sub.display_name, search_l) || icontains(sub.category, search_l);
        if (filter.only_writable || !sub_matches) {
            std::erase_if(sub.properties, [&](const PropertyEntry& p) {
                if (filter.only_writable && !p.writable) return true;
                if (!sub_matches && !icontains(p.key, search_l) && !icontains(p.label, search_l) &&
                    !icontains(p.description, search_l)) {
                    return true;
                }
                return false;
            });
            if (!sub_matches && sub.properties.empty()) continue;
            if (filter.only_writable && sub.properties.empty()) continue;
        }

        snap.total_properties += static_cast<u32>(sub.properties.size());
        snap.subsystems.push_back(std::move(sub));
    }

    snap.subsystem_count = static_cast<u32>(snap.subsystems.size());
    snap.snapshot_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++snapshot_calls_;
    last_snapshot_ms_ = snap.snapshot_ms;
    return snap;
}

Result<PropertyEntry> SubsystemInspector::get_property(std::string_view subsystem_id,
                                                       std::string_view key) const {
    if (!enabled_) {
        return make_error(ErrorCode::InvalidArgument, "inspector: inspector is disabled.");
    }
    ISubsystemAdapter* adapter = find_adapter(subsystem_id);
    if (!adapter) {
        return make_error(ErrorCode::NotFound, "inspector: unknown subsystem.", std::string(subsystem_id));
    }
    const SubsystemSnapshot sub = adapter->snapshot();
    for (const PropertyEntry& p : sub.properties) {
        if (p.key == key) return p;
    }
    return make_error(ErrorCode::NotFound, "inspector: unknown property.", std::string(key));
}

Result<PropertyChange> SubsystemInspector::set_property(std::string_view subsystem_id,
                                                        std::string_view key,
                                                        std::string_view value) {
    if (!enabled_) {
        return make_error(ErrorCode::InvalidArgument, "inspector: inspector is disabled.");
    }
    ISubsystemAdapter* adapter = find_adapter(subsystem_id);
    if (!adapter) {
        return make_error(ErrorCode::NotFound, "inspector: unknown subsystem.", std::string(subsystem_id));
    }
    const SubsystemSnapshot sub = adapter->snapshot();
    const PropertyEntry* meta = nullptr;
    for (const PropertyEntry& p : sub.properties) {
        if (p.key == key) {
            meta = &p;
            break;
        }
    }
    if (!meta) {
        return make_error(ErrorCode::NotFound, "inspector: unknown property.", std::string(key));
    }
    if (auto valid = validate_against_meta(*meta, value); !valid) {
        return std::unexpected(valid.error());
    }
    auto res = adapter->set_property(key, value);
    if (res) {
        ++modify_calls_;
    }
    return res;
}

BatchModifyResult SubsystemInspector::set_properties(std::span<const ModifyRequest> requests) {
    BatchModifyResult out{};
    out.changes.reserve(requests.size());
    for (const ModifyRequest& req : requests) {
        auto r = set_property(req.subsystem, req.key, req.value);
        if (r) {
            ++out.applied;
            out.changes.push_back(std::move(*r));
        } else {
            ++out.failed;
            out.changes.push_back(PropertyChange{
                .ok = false,
                .subsystem = req.subsystem,
                .key = req.key,
                .error = describe(r.error()),
            });
        }
    }
    out.ok = (out.failed == 0);
    return out;
}

InspectorStats SubsystemInspector::stats() const noexcept {
    return InspectorStats{
        .enabled = enabled_,
        .registered_subsystems = static_cast<u32>(adapters_.size()),
        .snapshot_calls = snapshot_calls_,
        .modify_calls = modify_calls_,
        .last_snapshot_ms = last_snapshot_ms_,
    };
}

Result<bool> parse_bool(std::string_view text) {
    const std::string s = to_lower_ascii(trim(text));
    if (s == "true" || s == "1" || s == "yes" || s == "on") return true;
    if (s == "false" || s == "0" || s == "no" || s == "off") return false;
    return make_error(ErrorCode::ParseError, "inspector: invalid boolean value.", std::string(text));
}

Result<i64> parse_i64(std::string_view text) {
    const std::string_view s = trim(text);
    i64 val = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return make_error(ErrorCode::ParseError, "inspector: invalid integer value.", std::string(text));
    }
    return val;
}

Result<f64> parse_f64(std::string_view text) {
    const std::string_view s = trim(text);
    f64 val = 0.0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), val);
    if (ec != std::errc{} || ptr != s.data() + s.size() || !std::isfinite(val)) {
        return make_error(ErrorCode::ParseError, "inspector: invalid float value.", std::string(text));
    }
    return val;
}

Result<std::array<f32, 3>> parse_vec3(std::string_view text) {
    std::string_view s = trim(text);
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
        s.remove_prefix(1);
        s.remove_suffix(1);
    }
    std::array<f32, 3> out{};
    usize idx = 0;
    while (!s.empty() && idx < 3) {
        const usize sep = s.find_first_of(", ");
        const std::string_view tok = trim(sep == std::string_view::npos ? s : s.substr(0, sep));
        if (!tok.empty()) {
            auto v = parse_f64(tok);
            if (!v) return std::unexpected(v.error());
            out[idx++] = static_cast<f32>(*v);
        }
        if (sep == std::string_view::npos) break;
        s.remove_prefix(sep + 1);
    }
    if (idx != 3) {
        return make_error(ErrorCode::ParseError, "inspector: vec3 requires 3 numbers.", std::string(text));
    }
    return out;
}

std::string format_bool(bool v) {
    return v ? "true" : "false";
}

std::string format_f64(f64 v, i32 precision) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision) << v;
    return oss.str();
}

std::string format_vec3(const std::array<f32, 3>& v, i32 precision) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision) << "[" << v[0] << ", " << v[1] << ", " << v[2] << "]";
    return oss.str();
}

Result<std::string> snapshot_to_json(const InspectorSnapshot& snap) {
    std::string out;
    if (glz::write_json(snap, out)) {
        return make_error(ErrorCode::ParseError, "inspector: failed to serialize InspectorSnapshot.");
    }
    return out;
}

Result<std::string> stats_to_json(const InspectorStats& stats) {
    std::string out;
    if (glz::write_json(stats, out)) {
        return make_error(ErrorCode::ParseError, "inspector: failed to serialize InspectorStats.");
    }
    return out;
}

Result<std::string> modify_result_to_json(const BatchModifyResult& res) {
    std::string out;
    if (glz::write_json(res, out)) {
        return make_error(ErrorCode::ParseError, "inspector: failed to serialize BatchModifyResult.");
    }
    return out;
}

} // namespace yr::inspector
