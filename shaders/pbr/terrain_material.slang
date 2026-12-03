// ECR-G01 terrain material (filled in by the splat/triplanar material commit).

struct TerrainSurface {
    float3 albedo;
    float3 normal;
    float roughness;
    float metallic;
};

TerrainSurface terrain_surface(float3 world_pos, float2 local_xz, float3 N) {
    TerrainSurface s;
    s.albedo = float3(0.5f, 0.5f, 0.5f);
    s.normal = N;
    s.roughness = 0.9f;
    s.metallic = 0.0f;
    return s;
}
