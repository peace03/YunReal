// ECR-G04 wind field (identity until the wind commit): world-space displacement of a foliage vertex.
#pragma once
#include "foliage_common.slang"

struct FoliageWindVertex {
    float3 base;     // instance base (world)
    float3 rel;      // rotated, scaled local position relative to the base
    float3 normal;   // world normal
    float4 color;    // COLOR_0 (r flutter, g jitter, b phase, a thickness)
    bool has_color;
    float scale;
    uint seed;
};

float3 foliage_wind_displacement(FoliageWindVertex v, bool previous) {
    return float3(0.0f, 0.0f, 0.0f);
}
