#pragma once

#include <string_view>

namespace yr::scene::detail {

// Built-in look presets. All values are original YunReal choices expressed on the existing
// PostProcessVolume / SkyAtmosphere / DirectionalLight fields. tonemap_look 1 = the punchy AgX
// variant; white_balance is a linear RGB gain (a warm light is R > 1 > B). Every photographic preset
// (all but studio_pbr) turns on the item 176 finish: terrain rock detail, film grain and a faint lens
// chromatic aberration, so an AI-built scene gets it with its look. surface_detail stays opt-in (too
// little visible gain on scanned / textured assets for its G-buffer cost, see detail_tricks_2026).
inline constexpr std::string_view kBuiltinLookPresetsJson = R"JSON({"presets":[
{"name":"studio_pbr","description":"Neutral studio: even key light, no haze, clean tone curve for material review.",
 "look":{"sun_elevation_deg":50,"sun_azimuth_deg":30,
  "directional_light":{"color":[1,1,1],"intensity_lux":60000},
  "post_process_volume":{"tonemap_look":0,"tonemap_contrast":1.0,"tonemap_saturation":1.0,"exposure_ev":0,
   "white_balance":[1,1,1],"bloom_intensity":0.04,"bloom_threshold":1.2,"vignette_intensity":0,
   "chromatic_aberration":0,"lens_flare_intensity":0,"volumetric_fog_enabled":false,"fog_density":0}}},
{"name":"cinematic_agx","description":"Filmic punchy AgX: lifted contrast, slightly muted color, soft bloom and vignette.",
 "look":{"post_process_volume":{"rock_detail":1,"film_grain":0.2,
   "tonemap_look":1,"tonemap_contrast":1.12,"tonemap_saturation":0.95,
   "exposure_ev":-0.3,"white_balance":[1.03,1,0.96],"bloom_intensity":0.12,"bloom_threshold":0.9,
   "vignette_intensity":0.3,"chromatic_aberration":0.05,"lens_flare_intensity":0.05}}},
{"name":"daylight_exterior","description":"Clear high-sun exterior day with thin clouds and light aerial perspective.",
 "look":{"sun_elevation_deg":55,"sun_azimuth_deg":140,
  "directional_light":{"color":[1,0.97,0.92],"intensity_lux":100000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":20,"cloud_enabled":true,"cloud_coverage":0.35,"cloud_type":0.6},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":0,"tonemap_contrast":1.0,"tonemap_saturation":1.05,"exposure_ev":0,
   "white_balance":[1,1,1],"fog_density":0.006,"aerial_perspective_strength":1.0,"vignette_intensity":0.1,
   "bloom_intensity":0.06}}},
{"name":"cine_golden_hour","description":"Low warm sun, long haze, saturated punchy grade.",
 "look":{"sun_elevation_deg":6,"sun_azimuth_deg":250,
  "directional_light":{"color":[1,0.62,0.32],"intensity_lux":45000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":22,"cloud_enabled":false},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":1,"tonemap_contrast":1.1,"tonemap_saturation":1.1,"exposure_ev":0.3,
   "white_balance":[1.08,1,0.88],"bloom_intensity":0.15,"bloom_threshold":0.85,"vignette_intensity":0.28,
   "fog_density":0.012,"fog_anisotropy":0.75,"aerial_perspective_strength":1.2}}},
{"name":"cine_storm","description":"Heavy overcast storm: cold dim light, dense cloud deck, desaturated and dark.",
 "look":{"sun_elevation_deg":20,"sun_azimuth_deg":200,
  "directional_light":{"color":[0.75,0.8,0.9],"intensity_lux":18000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":12,"cloud_enabled":true,"cloud_coverage":0.95,
   "cloud_type":0.7,"cloud_density":1.4,"cloud_shadow_strength":1.0},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":1,"tonemap_contrast":1.15,"tonemap_saturation":0.75,"exposure_ev":-0.5,
   "white_balance":[0.94,0.98,1.06],"bloom_intensity":0.05,"vignette_intensity":0.35,"fog_density":0.03,
   "aerial_perspective_strength":1.4}}},
{"name":"jeju_morning_haze","description":"Jeju morning: low east sun through sea haze, soft contrast, warm lift.",
 "look":{"sun_elevation_deg":14,"sun_azimuth_deg":100,
  "directional_light":{"color":[1,0.88,0.72],"intensity_lux":38000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":20,"cloud_enabled":true,"cloud_coverage":0.4,"cloud_type":0.3},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":0,"tonemap_contrast":0.95,"tonemap_saturation":0.9,"exposure_ev":0.2,
   "white_balance":[1.03,1,0.95],"bloom_intensity":0.14,"bloom_threshold":0.8,"vignette_intensity":0.12,
   "fog_density":0.02,"fog_height_falloff":0.02,"fog_max_distance":400,"fog_anisotropy":0.7,
   "aerial_perspective_strength":1.6}}},
{"name":"jeju_overcast_wind","description":"Jeju windy overcast: flat stratus deck drifting fast, cool cast, muted color.",
 "look":{"sun_elevation_deg":35,"sun_azimuth_deg":210,
  "directional_light":{"color":[0.85,0.9,0.95],"intensity_lux":30000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":15,"cloud_enabled":true,"cloud_coverage":0.85,
   "cloud_type":0.2,"cloud_wind":[28,6]},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":0,"tonemap_contrast":0.98,"tonemap_saturation":0.85,"exposure_ev":0,
   "white_balance":[0.98,1,1.03],"bloom_intensity":0.06,"vignette_intensity":0.15,"fog_density":0.014}}},
{"name":"jeju_golden_coast","description":"Jeju west coast sunset: low amber sun over the sea, rich warm grade.",
 "look":{"sun_elevation_deg":9,"sun_azimuth_deg":270,
  "directional_light":{"color":[1,0.7,0.42],"intensity_lux":52000},
  "sky_atmosphere":{"dynamic_sky":true,"sun_intensity":21,"cloud_enabled":true,"cloud_coverage":0.3,"cloud_type":0.4},
  "post_process_volume":{"rock_detail":1,"film_grain":0.2,"chromatic_aberration":0.002,
   "tonemap_look":1,"tonemap_contrast":1.06,"tonemap_saturation":1.15,"exposure_ev":0.2,
   "white_balance":[1.06,1,0.9],"bloom_intensity":0.12,"bloom_threshold":0.85,"vignette_intensity":0.2,
   "fog_density":0.01,"aerial_perspective_strength":1.3}}}
]})JSON";

} // namespace yr::scene::detail
