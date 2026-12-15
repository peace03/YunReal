#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::render {

// VFX recipe format v0 (AI VFX P1). Declarative JSON validated against
// schemas/yun.vfx.schema.json; these aggregates mirror that schema (defaults = schema defaults).

struct VfxEmitterDesc {
    std::string shape = "point"; ///< point | sphere | disc | ring (disc/ring lie in the plane normal to `direction`)
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 radius = 0.0f;
    std::array<f32, 3> direction{0.0f, 1.0f, 0.0f};
    f32 spread = 0.0f; ///< 0 = along `direction`, 1 = hemisphere, 2 = full sphere
    std::array<f32, 2> speed{1.0f, 1.0f}; ///< min, max
};

/// Rankine vortex velocity field around a line through `origin` along `axis`.
struct VfxVortexDesc {
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> axis{0.0f, 1.0f, 0.0f};
    f32 tangential = 0.0f;  ///< swirl speed (m/s) at core_radius
    f32 radial = 0.0f;      ///< outward speed (m/s); negative pulls inward
    f32 lift = 0.0f;        ///< speed along the axis (m/s)
    f32 core_radius = 0.25f;
};

struct VfxNoiseDesc {
    f32 strength = 0.0f; ///< m/s
    f32 frequency = 1.0f;
};

/// P4 flat ground plane y = height (in effect space). Particles that cross it from above die (no
/// longer drawn until their lifetime ends, so the emission rate is kept) or bounce.
struct VfxGroundDesc {
    std::string response = "none"; ///< none | die | bounce
    f32 height = 0.0f;
    f32 bounce = 0.3f;   ///< bounce: fraction of the into-ground speed kept
    f32 friction = 0.2f; ///< bounce: fraction of the along-ground speed lost per bounce
};

struct VfxForcesDesc {
    std::array<f32, 3> gravity{0.0f, 0.0f, 0.0f};
    f32 drag = 0.0f; ///< 1/s: how fast velocity follows the vortex+noise field (0 = ballistic)
    VfxVortexDesc vortex;
    VfxNoiseDesc noise;
    VfxGroundDesc ground; ///< P4
};

/// AI VFX P3 common semantic knobs. Every default is the identity: a recipe without knobs is
/// unchanged bit for bit. Baked into the low-level fields at parse time (see bake_vfx_knobs).
struct VfxColorKnob {
    f32 hue = 0.0f;        ///< degrees, rotates rgb around the grey axis
    f32 saturation = 1.0f; ///< x chroma around Rec.709 luma
};

struct VfxKnobs {
    f32 intensity = 1.0f;   ///< x intensity, emissive (brightness / bloom)
    f32 scale = 1.0f;       ///< x every length: emitter, sizes, speeds, forces (recipe level: bounds too)
    f32 speed = 1.0f;       ///< x playback rate: velocities, drag, 1/lifetime (same shape, faster)
    f32 density = 1.0f;     ///< x particle count
    f32 lifetime = 1.0f;    ///< x lifetime and count (emission rate kept: longer plumes and trails)
    f32 readability = 0.0f; ///< 0..1 boost of far-LOD layers: size, count, alpha
    VfxColorKnob color;
};

/// Cheap-fake ①: the sprite plays a baked flipbook (vfx_flipbook.hpp) instead of a procedural mask.
/// The atlas R channel scales the colour (fire: heat ramp, smoke: self-shadowed shade), G is the
/// opacity. Empty `source` = off (the layer renders exactly as before).
struct VfxFlipbookDesc {
    std::string source;          ///< "" (off) | fire | smoke
    f32 fps = 24.0f;             ///< frames per second of playback (64 looping frames)
    bool motion_vectors = true;  ///< blend neighbouring frames along the baked motion (no stepping)
    u32 resolution = 128;        ///< baked cell size in pixels (16..256)
    bool random_start = true;    ///< each particle starts at a random frame
};

struct VfxLayerDesc {
    std::string name;
    std::string renderer = "sprite"; ///< sprite | ribbon
    u32 count = 100;                  ///< particles (sprite) or ribbons (ribbon)
    f32 lifetime_sec = 1.0f;
    f32 lifetime_jitter = 0.0f; ///< 0..1 fraction of lifetime removed at random
    VfxEmitterDesc emitter;
    VfxForcesDesc forces;
    std::array<f32, 2> size{0.1f, 0.1f}; ///< start, end (sprite edge / ribbon width, meters)
    std::array<f32, 4> color_start{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> color_end{1.0f, 1.0f, 1.0f, 0.0f};
    f32 intensity = 1.0f; ///< HDR multiplier on rgb (values above the bloom threshold glow)
    f32 fade_in = 0.0f;   ///< fraction of the lifetime used to fade alpha in
    std::string blend = "alpha"; ///< alpha | additive
    u32 ribbon_points = 16;      ///< trail samples per ribbon (one per simulation step)
    // AI VFX P2 (read only by the quality-floor renderer).
    /// Zoom LODs the layer draws at (near | combat | far): e.g. fine detail ["near", "combat"],
    /// a minimum-zoom silhouette layer ["far"]. See vfx_select_lod.
    std::vector<std::string> lods{"near", "combat", "far"};
    std::string min_tier = "low"; ///< P2 scalability: dropped below this tier (low | medium | high)
    f32 soft = 0.15f;    ///< P2 soft particles: alpha fades over this many meters before opaque geometry (0 = hard cut)
    f32 lit = 0.0f;      ///< P2 0 = unlit emission (P1 look) .. 1 = colour lit by the scene sun + ambient (smoke, dust)
    f32 emissive = 0.0f; ///< P2 extra HDR emission (x colour) added after lighting; drives bloom on lit layers
    // AI VFX P3.
    std::string motif;                   ///< preset the layer was expanded from (kVfxMotifNames); informational after parse
    std::string emission = "continuous"; ///< continuous (count / lifetime per second) | burst (all at once, every lifetime)
    u32 bands = 0;                       ///< toon shading: alpha / light quantised into this many steps (0 = smooth)
    VfxKnobs knobs;                      ///< per-layer knobs, combined with the recipe's (baked, identity after parse)
    // AI VFX P4 (environment effects). Sprites only; ribbons ignore them.
    std::string orient = "camera"; ///< camera: screen-aligned square | velocity: long axis along the motion (rain, sparks)
    f32 stretch = 0.0f;            ///< velocity: seconds of motion added to the length (length += |v| x stretch)
    f32 aspect = 1.0f;             ///< length / width of the sprite (velocity: along the motion; camera: screen up)
    std::string mask = "soft";     ///< soft (1 - r^2) | disc (hard round) | spark (sharp core) | ring | puff (noise-eroded smoke)
    VfxFlipbookDesc flipbook;      ///< cheap-fake ①: main-renderer sprites only (vfx-review draws the mask)
};

struct VfxBoundsDesc {
    std::array<f32, 3> min{-1.0f, 0.0f, -1.0f};
    std::array<f32, 3> max{1.0f, 2.0f, 1.0f};
};

/// P2 minimum-zoom readability gate (vfx-review --p2): every far-zoom still, both backgrounds, all
/// 8 yaws must reach these. coverage = fraction of pixels the effect visibly changes (any channel
/// >= 8/255 vs the background-only render); contrast = mean |luma delta| (0..1) over those pixels.
struct VfxReadabilityDesc {
    f32 min_far_coverage = 0.005f; ///< the review far camera fits the bounds sphere to ~1.7% of the screen
    ///< (s = 0.20); the design's "RTS minimum zoom >= 2%" belongs to a game camera profile (P3)
    f32 min_far_contrast = 0.06f;
};

/// P2 particle budget per scalability tier: simulated slots (sprites + ribbons) over all layers.
struct VfxBudgetDesc {
    u32 low = 8192;
    u32 medium = 32768;
    u32 high = 131072;
};

struct VfxRecipe {
    std::string version = "0";
    std::string name;
    u64 seed = 42;
    f32 duration_sec = 3.0f; ///< length of the review clip (GIF)
    f32 prewarm_sec = 2.0f;  ///< simulated before the first still / clip frame
    VfxBoundsDesc bounds;    ///< framing volume for the review cameras
    std::vector<VfxLayerDesc> layers;
    // AI VFX P2 (read only by the quality-floor renderer, `vfx-review --p2`).
    std::string sort = "depth"; ///< depth: particles of this effect back-to-front over all layers | none: recipe/slot order
    i32 sort_priority = 0;
    VfxReadabilityDesc readability;
    VfxBudgetDesc budget;      ///< between effects: higher draws later (on top); ties sort back-to-front by bounds centre
    // AI VFX P3.
    VfxKnobs knobs;                  ///< recipe-wide knobs (baked, identity after parse)
    std::string style = "realistic"; ///< style profile (kVfxStyleNames), baked at parse time
    std::string camera = "review";   ///< camera profile the review sheet and its gates use (kVfxCameraNames)
    /// Cheap-fake ⑤ (main renderer only): "half" draws the effect into a half-resolution offscreen
    /// target (2x2-nearest depth) composited with a depth-aware upsample, before the full-resolution
    /// effects and the deferred transparents. For soft, overdraw-heavy effects (smoke, dust, fog).
    std::string resolution = "full";
};

/// AI VFX P3 axes. Motifs the current renderer expresses honestly (screen and decal/dissolve need
/// renderer plugins that do not exist yet and are rejected with a fix hint).
inline constexpr std::array<std::string_view, 10> kVfxMotifNames{"burst", "sustained", "trail", "field", "ambient", "impact",
                                                                 "rain", "smoke", "embers", "spray"};
inline constexpr std::array<std::string_view, 5> kVfxMaskNames{"soft", "disc", "spark", "ring", "puff"};
inline constexpr std::array<std::string_view, 2> kVfxStyleNames{"realistic", "toon"};
inline constexpr std::array<std::string_view, 3> kVfxCameraNames{"review", "topdown", "fps"};

/// Bakes recipe x layer knobs into the low-level fields and resets them to the identity
/// (idempotent). Identity knobs change nothing.
void bake_vfx_knobs(VfxRecipe& recipe);

/// Applies a style profile in place ("realistic" = unchanged; "toon" = 3 shading bands, +30%
/// saturation, half glow) and records it in recipe.style.
[[nodiscard]] Result<void> apply_vfx_style(VfxRecipe& recipe, std::string_view style);

/// One linter finding: `fix` says how to resolve it.
struct VfxLintIssue {
    std::string severity; ///< error | warning
    std::string path;     ///< JSON path, e.g. $.layers[2].lods
    std::string message;
    std::string fix;
};

/// Static checks on a parsed recipe that the schema cannot express (likely-invisible layers, no
/// far-LOD layer, emitters outside the bounds, burst stills that miss the burst, over budget).
[[nodiscard]] std::vector<VfxLintIssue> lint_vfx_recipe(const VfxRecipe& recipe);

inline constexpr u32 kVfxMaxLayers = 64; ///< over all effects of a frame (a recipe holds at most 16); the LOD layer mask is 64 bits
inline constexpr u32 kVfxMaxSlots = 1u << 18; ///< particles + ribbons over all layers
inline constexpr u32 kVfxMaxRibbonPoints = 64;

/// Zoom LOD by projected size: s = bounds radius / (distance * tan(fov_y / 2)) (fraction of the half
/// screen height). LOD 0 "near" if s >= [0], 1 "combat" if s >= [1], else 2 "far". The review
/// cameras (vfx-review near/combat/far) land at s ~ 0.79 / 0.39 / 0.20.
inline constexpr std::array<f32, 2> kVfxLodScreenThresholds{0.55f, 0.28f};
inline constexpr std::array<std::string_view, 3> kVfxLodNames{"near", "combat", "far"};

/// P2 scalability tier (defined inside the VFX module only; the engine has no global quality tier).
enum class VfxTier : u32 { Low = 0, Medium, High };
inline constexpr std::array<std::string_view, 3> kVfxTierNames{"low", "medium", "high"};
inline constexpr std::array<f32, 3> kVfxTierCountScale{0.25f, 0.5f, 1.0f};

[[nodiscard]] Result<VfxTier> parse_vfx_tier(std::string_view name);

/// Recipe as run at `tier`: layers whose min_tier is above it are dropped, counts are scaled by
/// kVfxTierCountScale, then, if the total still exceeds that tier's budget, every layer is attenuated
/// proportionally (at least 1 each, the sum never above the budget). Fails when no layer is left or
/// the budget is below the number of active layers. High tier within budget is the recipe unchanged.
[[nodiscard]] Result<VfxRecipe> apply_vfx_tier(const VfxRecipe& recipe, VfxTier tier);

/// LOD index 0..2 for screen fraction `s` (see kVfxLodScreenThresholds).
[[nodiscard]] u32 vfx_lod_for_screen_fraction(f32 s) noexcept;
/// True when `layer.lods` lists the LOD.
[[nodiscard]] bool vfx_layer_in_lod(const VfxLayerDesc& layer, u32 lod) noexcept;

/// Validates `json` against `schema_json` (JSON Schema subset: type, properties, required,
/// additionalProperties, enum, minimum/maximum, minItems/maxItems, items, minLength, $ref) and
/// returns the recipe. Errors name the offending JSON path. A schema keyword outside that subset,
/// or one with the wrong JSON type, is itself a SchemaValidationError.
/// P3: layers naming a `motif` are first deep-merged over that motif's preset (the layer's own keys
/// win); after validation the knobs are baked and the style profile applied (`style` overrides the
/// recipe's own). Error messages end with " Fix: ..." saying how to resolve them.
[[nodiscard]] Result<VfxRecipe> parse_vfx_recipe(std::string_view json, std::string_view schema_json,
                                                 std::string_view style = {});

/// Reads the recipe file and validates it against schemas/yun.vfx.schema.json.
[[nodiscard]] Result<VfxRecipe> load_vfx_recipe(const std::filesystem::path& path, std::string_view style = {});

/// P4: sRGB hex "#rrggbb" or "#rrggbbaa" -> linear RGBA (alpha stays linear 0..1). Fails on any
/// other text.
[[nodiscard]] Result<std::array<f32, 4>> parse_vfx_hex_color(std::string_view hex);

/// Motif preset (a layer JSON fragment) or empty when unknown.
[[nodiscard]] std::string_view vfx_motif_preset(std::string_view motif) noexcept;

/// Locates schemas/yun.vfx.schema.json (walks up from the working directory, then this source tree).
[[nodiscard]] Result<std::filesystem::path> find_vfx_recipe_schema();

} // namespace yr::render
