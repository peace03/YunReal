#pragma once

// Phase H-d: trim sheets. One PBR sheet holds horizontal strips (wall panel, baseboard, pipe, ...)
// that tile along U; every face of a modular level or an imported hard-surface mesh is mapped to the
// strip of its role at the sheet's constant texel density, so one material covers everything.
// File format: trim_sheet.json (schemas/yun.trim_sheet.schema.json).

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yr::asset {

/// Horizontal band of the sheet. V follows the image: 0 = top row, 1 = bottom row.
struct TrimStrip {
    std::string id;   ///< unique; empty = role
    std::string role; ///< see trim_role_known()
    f32 v_min = 0.0f;
    f32 v_max = 0.0f;
    /// Pattern pitch along U (m): rows may be shifted by whole pitches. 0 = one sheet width.
    f32 pitch_m = 0.0f;
};

/// One PBR channel: image file (next to the JSON) and, for packed maps, the channel holding it.
struct TrimMap {
    std::string path;
    std::string channel; ///< "" (whole image) | r | g | b
};

/// roughness / metallic / ao use the engine's packed layout: ao r, roughness g, metallic b.
struct TrimMaps {
    TrimMap albedo;
    TrimMap normal;
    TrimMap roughness;
    TrimMap metallic;
    TrimMap ao;
};

struct TrimLicense {
    std::string spdx;
    std::string source;
    std::string author;
};

struct TrimSheet {
    std::string version = "1.0";
    std::string name;
    std::array<u32, 2> texture_size{0, 0}; ///< pixels (width, height)
    f32 texels_per_meter = 0.0f;           ///< constant density of every mapped face
    u32 gutter_px = 0;                     ///< replicated rows above and below each strip
    std::string material;                  ///< .yun.mat.json next to the JSON
    TrimMaps maps{};
    TrimLicense license{};
    std::vector<TrimStrip> strips;

    [[nodiscard]] f32 width_m() const noexcept { return static_cast<f32>(texture_size[0]) / texels_per_meter; }
    [[nodiscard]] f32 strip_height_m(const TrimStrip& s) const noexcept {
        return (s.v_max - s.v_min) * static_cast<f32>(texture_size[1]) / texels_per_meter;
    }
};

/// wall_panel | bevel_edge | baseboard | door_frame | pipe | vent | bolt_strip | floor_panel
[[nodiscard]] bool trim_role_known(std::string_view role) noexcept;

[[nodiscard]] Result<void> validate_trim_sheet(const TrimSheet& sheet);
/// Unknown keys are errors: a misspelt field must not silently fall back to a default.
[[nodiscard]] Result<TrimSheet> parse_trim_sheet(std::string_view json);
/// parse_trim_sheet plus: the material and every map exist next to the file.
[[nodiscard]] Result<TrimSheet> load_trim_sheet(const std::filesystem::path& path);

/// First strip of `role`; floor_panel falls back to wall_panel, anything else missing = nullptr.
[[nodiscard]] const TrimStrip* find_trim_strip(const TrimSheet& sheet, std::string_view role) noexcept;
/// Lowest strip that still covers `height_m`; the tallest one when none does (role "auto").
[[nodiscard]] const TrimStrip* pick_trim_strip(const TrimSheet& sheet, f32 height_m) noexcept;

/// Planar rectangle. Outward normal = cross(right, up). `u0_m` / `v0_m` are the strip coordinates
/// (m) of `corner`: pass world positions so neighbouring coplanar faces continue seamlessly.
struct TrimQuad {
    std::array<f32, 3> corner{};
    std::array<f32, 3> right{1.0f, 0.0f, 0.0f}; ///< unit, along the strip
    std::array<f32, 3> up{0.0f, 1.0f, 0.0f};    ///< unit, across the strip (toward v_min)
    f32 length_m = 0.0f;
    f32 height_m = 0.0f;
    f32 u0_m = 0.0f;
    f32 v0_m = 0.0f;
    u32 shift_seed = 0; ///< != 0: each strip row is offset by a pseudo-random number of pitches
};

/// Appends the quad, cut into rows wherever it is taller than the strip (never stretched).
void append_trim_quad(MeshAsset& mesh, const TrimSheet& sheet, const TrimStrip& strip, const TrimQuad& quad);

struct TrimMapOptions {
    std::string role = "auto"; ///< for parts no rule matches; "auto" = strip by face height
    /// (part of a mesh / node / material name, role), first match wins.
    std::vector<std::pair<std::string, std::string>> part_roles;
    f32 scale = 1.0f; ///< model units -> meters
};

/// Texel density actually present in a mapped mesh, and how much of it lies on which strip.
struct TrimMeshStats {
    u64 triangles = 0;
    f32 density_min = 0.0f; ///< texels per meter, over both UV axes of every triangle
    f32 density_max = 0.0f;
    u64 outside_strip = 0;  ///< triangles whose V range is not inside exactly one strip
    std::vector<std::pair<std::string, f32>> area_m2; ///< strip id -> mapped area
};
[[nodiscard]] TrimMeshStats measure_trim_mesh(const MeshAsset& mesh, const TrimSheet& sheet, f32 scale = 1.0f);

/// Re-maps every node of a loaded model (baked to model space) by planar faces: coplanar triangles
/// share one origin, are cut at strip rows and keep their vertex normals.
[[nodiscard]] Result<MeshAsset> map_scene_to_trim(const SceneAsset& scene, const TrimSheet& sheet,
                                                  const TrimMapOptions& options);

/// Geometry-only .glb of one mesh (the sheet's .yun.mat.json goes on the MeshRenderer).
[[nodiscard]] Result<void> write_trim_glb(const MeshAsset& mesh, const std::filesystem::path& path);

} // namespace yr::asset
