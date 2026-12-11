#include "yunreal/asset/shader_compiler.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

namespace {

constexpr const char* kSource = R"(
struct V { float4 pos : SV_Position; };
struct P { uint n; };

[shader("mesh")][numthreads(32, 1, 1)][outputtopology("triangle")]
void meshMain(uint tid : SV_GroupIndex, out vertices V verts[3], out indices uint3 tris[1]) {
    SetMeshOutputCounts(3, 1);
    if (tid < 3) verts[tid].pos = float4(float(tid), 0, 0, 1);
    if (tid == 0) tris[0] = uint3(0, 1, 2);
}

[shader("amplification")][numthreads(32, 1, 1)]
void taskMain() { P p; p.n = 1; DispatchMesh(1, 1, 1, p); }

RaytracingAccelerationStructure tlas;
RWStructuredBuffer<float> outBuf;

[shader("compute")][numthreads(8, 1, 1)]
void rayQueryMain(uint3 id : SV_DispatchThreadID) {
    RayQuery<RAY_FLAG_NONE> q;
    RayDesc r; r.Origin = float3(0, 0, 0); r.Direction = float3(0, 0, 1); r.TMin = 0; r.TMax = 100;
    q.TraceRayInline(tlas, RAY_FLAG_NONE, 0xff, r);
    while (q.Proceed()) {}
    outBuf[id.x] = float(q.CommittedStatus());
}
)";

} // namespace

TEST_CASE("Slang compiles Task/Mesh/RayQuery shaders to SPIR-V", "[meshlet][slang]") {
    const auto path = yr::test::unique_temp_path("yr_mesh_stage_test.slang");
    {
        std::ofstream out(path);
        out << kSource;
    }
    auto compiler = yr::asset::create_slang_compiler();
    REQUIRE(compiler.has_value());

    for (const char* entry : {"meshMain", "taskMain", "rayQueryMain"}) {
        yr::asset::ShaderCompileDesc desc;
        desc.source_path = path.string();
        desc.entry_point = entry;
        auto compiled = (*compiler)->compile(desc);
        INFO(entry);
        REQUIRE(compiled.has_value());
        CHECK_FALSE(compiled->bytecode.empty());
    }
    std::filesystem::remove(path);
}
