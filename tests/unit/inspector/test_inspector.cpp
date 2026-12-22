// Item 229 (Phase F3-A): unit tests for engine/inspector (SubsystemBrowser MIT pattern).

#include "yunreal/inspector/subsystem_inspector.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;
using namespace yr::inspector;

namespace {

class MockAdapter final : public ISubsystemAdapter {
public:
    MockAdapter(std::string id, std::string category, bool active)
        : id_(std::move(id)), category_(std::move(category)), active_(active) {}

    std::string_view id() const noexcept override { return id_; }

    SubsystemInfo info() const override {
        return SubsystemInfo{
            .id = id_,
            .display_name = "Mock " + id_,
            .category = category_,
            .description = "Mock subsystem for tests",
            .active = active_,
            .initialized = true,
            .property_count = 4,
            .writable_count = 3,
        };
    }

    SubsystemSnapshot snapshot() const override {
        ++snapshot_count;
        return SubsystemSnapshot{
            .id = id_,
            .display_name = "Mock " + id_,
            .category = category_,
            .description = "Mock subsystem for tests",
            .active = active_,
            .initialized = true,
            .properties = {
                {.key = "bodies", .label = "Bodies", .type = "int", .value = std::to_string(bodies), .writable = false},
                {.key = "volume",
                 .label = "Volume",
                 .type = "float",
                 .value = format_f64(volume, 2),
                 .writable = true,
                 .min_value = 0.0,
                 .max_value = 1.0},
                {.key = "mode",
                 .label = "Mode",
                 .type = "string",
                 .value = mode,
                 .writable = true,
                 .enum_values = {"clear", "rain", "storm"}},
                {.key = "gravity",
                 .label = "Gravity",
                 .type = "vec3",
                 .value = format_vec3(gravity, 2),
                 .writable = true},
            },
        };
    }

    Result<PropertyChange> set_property(std::string_view key, std::string_view value) override {
        if (key == "volume") {
            auto v = parse_f64(value);
            if (!v) return std::unexpected(v.error());
            const std::string old = format_f64(volume, 2);
            volume = *v;
            return PropertyChange{.ok = true, .subsystem = id_, .key = "volume", .old_value = old, .new_value = format_f64(volume, 2)};
        }
        if (key == "mode") {
            const std::string old = mode;
            mode = std::string(value);
            return PropertyChange{.ok = true, .subsystem = id_, .key = "mode", .old_value = old, .new_value = mode};
        }
        if (key == "gravity") {
            auto g = parse_vec3(value);
            if (!g) return std::unexpected(g.error());
            const std::string old = format_vec3(gravity, 2);
            gravity = *g;
            return PropertyChange{.ok = true, .subsystem = id_, .key = "gravity", .old_value = old, .new_value = format_vec3(gravity, 2)};
        }
        return make_error(ErrorCode::NotFound, "unknown key");
    }

    mutable u32 snapshot_count = 0;
    i64 bodies = 42;
    f64 volume = 0.75;
    std::string mode = "clear";
    std::array<f32, 3> gravity{0.0f, -9.81f, 0.0f};

private:
    std::string id_;
    std::string category_;
    bool active_ = true;
};

} // namespace

TEST_CASE("inspector: disabled by default and incurs zero adapter calls when off", "[inspector][phase-f3a]") {
    SubsystemInspector inspector;
    auto adapter = std::make_unique<MockAdapter>("physics", "Simulation", true);
    MockAdapter* raw = adapter.get();
    inspector.register_adapter(std::move(adapter));

    REQUIRE_FALSE(inspector.is_enabled());
    REQUIRE(inspector.list_subsystems().empty());

    const InspectorSnapshot snap = inspector.take_snapshot();
    REQUIRE_FALSE(snap.enabled);
    REQUIRE(snap.subsystems.empty());
    REQUIRE(raw->snapshot_count == 0);
    REQUIRE_FALSE(inspector.set_property("physics", "volume", "0.5").has_value());
}

TEST_CASE("inspector: on-demand snapshot filtering and validated live property mutation", "[inspector][phase-f3a]") {
    SubsystemInspector inspector;
    auto phys = std::make_unique<MockAdapter>("physics", "Simulation", true);
    auto wx = std::make_unique<MockAdapter>("weather", "Environment", false);
    MockAdapter* phys_raw = phys.get();
    MockAdapter* wx_raw = wx.get();
    inspector.register_adapter(std::move(phys));
    inspector.register_adapter(std::move(wx));
    inspector.set_enabled(true);

    // Filtered snapshot touches only matching subsystem.
    const auto only_phys = inspector.take_snapshot({.subsystem = "physics"});
    REQUIRE(only_phys.enabled);
    REQUIRE(only_phys.subsystem_count == 1);
    REQUIRE(only_phys.subsystems[0].id == "physics");
    REQUIRE(phys_raw->snapshot_count == 1);
    REQUIRE(wx_raw->snapshot_count == 0);

    // Active-only filter excludes inactive weather adapter.
    const auto active_snap = inspector.take_snapshot({.only_active = true});
    REQUIRE(active_snap.subsystem_count == 1);
    REQUIRE(active_snap.subsystems[0].id == "physics");

    // Read-only property mutation is rejected.
    REQUIRE_FALSE(inspector.set_property("physics", "bodies", "99").has_value());
    // Out-of-bounds float is rejected.
    REQUIRE_FALSE(inspector.set_property("physics", "volume", "2.5").has_value());
    // Invalid enum value is rejected.
    REQUIRE_FALSE(inspector.set_property("physics", "mode", "volcano").has_value());

    // Valid mutations succeed and update live state.
    const std::vector<ModifyRequest> batch = {
        {.subsystem = "physics", .key = "volume", .value = "0.25"},
        {.subsystem = "physics", .key = "mode", .value = "storm"},
        {.subsystem = "physics", .key = "gravity", .value = "[0, -2.5, 0]"},
    };
    const BatchModifyResult res = inspector.set_properties(batch);
    REQUIRE(res.ok);
    REQUIRE(res.applied == 3);
    REQUIRE(res.failed == 0);
    REQUIRE(std::abs(phys_raw->volume - 0.25) < 1e-6);
    REQUIRE(phys_raw->mode == "storm");
    REQUIRE(std::abs(phys_raw->gravity[1] - (-2.5f)) < 1e-4f);

    // JSON serialization round-trips cleanly.
    const auto json = snapshot_to_json(inspector.take_snapshot());
    REQUIRE(json.has_value());
    REQUIRE(json->find("\"physics\"") != std::string::npos);
    REQUIRE(json->find("\"storm\"") != std::string::npos);
}
