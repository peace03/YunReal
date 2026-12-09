#pragma once

// Named cinematic look presets: a clean-room, data-only delta over the existing PostProcessVolume,
// SkyAtmosphere and DirectionalLight components. A caller-supplied partial override is merged on
// top of the preset values, field by field. Nothing here touches a live World.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <glaze/glaze.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::scene {

/// A partial edit of the look components. Each component entry is a JSON object that holds only
/// the fields to change; absent entries leave that component alone.
struct LookDelta {
    /// Sun elevation above the horizon (deg); sets the DirectionalLight pitch to -elevation.
    std::optional<f32> sun_elevation_deg;
    /// Sun azimuth: the yaw (deg) of the DirectionalLight Transform (engine YXZ convention).
    std::optional<f32> sun_azimuth_deg;
    std::optional<glz::raw_json> post_process_volume;
    std::optional<glz::raw_json> sky_atmosphere;
    std::optional<glz::raw_json> directional_light;
};

struct LookPreset {
    std::string name;
    std::string description;
    LookDelta look;
};

/// Pack file shape: {"presets":[{"name":"...","description":"...","look":{...}}]}.
struct LookPresetPack {
    std::vector<LookPreset> presets;
};

inline constexpr usize kMaxLookPackBytes = 256u * 1024u;
inline constexpr usize kMaxLookPackPresets = 64;

class LookPresetRegistry {
public:
    /// A registry holding the built-in presets (studio_pbr, cinematic_agx, daylight_exterior,
    /// cine_golden_hour, cine_storm, jeju_morning_haze, jeju_overcast_wind, jeju_golden_coast).
    [[nodiscard]] static LookPresetRegistry with_builtins();

    /// Adds a preset. Fails for a bad / duplicate name or a delta that does not parse into the
    /// look components (unknown field, wrong type). Built-in names cannot be replaced.
    [[nodiscard]] Result<void> add(LookPreset preset);

    /// Adds every preset of a pack JSON text (all or nothing). Returns the number added.
    [[nodiscard]] Result<usize> load_pack_json(std::string_view json);

    [[nodiscard]] const LookPreset* find(std::string_view name) const noexcept;
    [[nodiscard]] const std::vector<LookPreset>& presets() const noexcept { return presets_; }

private:
    std::vector<LookPreset> presets_;
};

/// Preset `name` with the partial `overrides_json` (a LookDelta object, may be empty) merged over
/// it: object fields merge recursively, every other value replaces.
[[nodiscard]] Result<LookDelta> resolve_look(const LookPresetRegistry& registry,
                                             std::string_view name,
                                             std::string_view overrides_json = {});

struct LookApplyReport {
    std::vector<std::string> components_changed; ///< "<entity>/<Component>"
    std::vector<std::string> entities_created;   ///< ids added because the scene had none
};

/// Applies the delta to every entity holding the component (creating a "look_*" entity when the
/// scene has none). On failure the document is unchanged.
[[nodiscard]] Result<LookApplyReport> apply_look(ecs::SceneDocument& doc, const LookDelta& delta);

} // namespace yr::scene
