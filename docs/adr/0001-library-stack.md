# ADR 0001: Open-Source Library Stack Selection for YunReal

- **Status**: Accepted (Phase 0)
- **Date**: 2026-12-01
- **Goal**: Maximize AI readability/editability, C++23 build simplicity, and AAA rendering/simulation capabilities on Windows (MSVC 2026 + RTX 3060 Ti).

## Selection Matrix

| Category | Chosen Library | License | Evaluated Alternatives | Why Chosen for YunReal (AI-Native AAA) |
| :--- | :--- | :--- | :--- | :--- |
| **1. ECS** | **Flecs** (v4.x) | MIT | EnTT, Bevy-style custom | Built-in `(Relationship, Target)` pairs (`ChildOf`, `IsA`), runtime reflection, native JSON serialization, declarative query DSL, archetype cache locality, and live Flecs Explorer reduce glue code dramatically. |
| **2. RHI** | **NVIDIA NVRHI** + **vk-bootstrap** (behind thin `yr_rhi`) | MIT | Raw Vulkan (`volk`+`VMA`), DiligentEngine, WebGPU/wgpu | Eliminates months of fragile raw Vulkan barrier/descriptor boilerplate while retaining native Vulkan 1.4, DX12 Ultimate, Bindless, Mesh Shaders (`dispatchMesh`), Hardware Ray Tracing (`VK_KHR_ray_query`, BLAS/TLAS), automatic state tracking, and clean headless `VkDevice` bootstrap. |
| **3. JSON / Schema / Reflection** | **Glaze** (C++23) | MIT | `nlohmann/json`, `yyjson` + `reflect-cpp`, `rapidjson` | Zero-macro C++23 aggregate reflection, automatic `glz::write_json_schema<T>()`, RFC 6902 JSON Patch & JSON Pointer, extreme parse speed, and official MSVC C++23 CI support. |
| **4. Shading Language** | **Slang** | Apache-2.0 w/ LLVM ext | HLSL (DXC), GLSL (glslang) | Modern module/interface/generics syntax, single-source SPIR-V + DXIL compilation, built-in shader reflection API for material schema sync, and runtime hot-reload. |
| **5. Gameplay Scripting** | **TypeScript** (`tsc` + `esbuild`) + **QuickJS-NG** | MIT | Hermes, V8, Luau, C# (.NET) | Highest LLM code generation reliability (TypeScript static types + `.d.ts`), pure-C CMake embedding (~300 KB), deterministic ref-counting GC (no stop-the-world stalls), ES2023/2024 compliance, and <30ms bytecode hot-reload. |
| **6. Job System** | **Taskflow** (+ Flecs MT) | MIT | `enkiTS`, `TBB`, `marl` | Expressive C++23 Task Dependency Graph (DAG) API (`precede`) and built-in graph dump/profiling match our frame & asset orchestration model. (`enkiTS` remains an optional leaf pool if micro-loops ever require lower dispatch overhead.) |
| **7. Windowing & Input** | **SDL3** | zlib | GLFW, Win32 raw | Modern Vulkan surface creation, HiDPI, raw mouse, gamepad/haptics, native file dialogs, and active cross-platform maintenance. |
| **8. 3D Assets & Geometry** | **fastgltf** + **meshoptimizer** + **libktx / stb / tinyexr** | MIT / Apache-2.0 | Assimp, cgltf, tinygltf | `fastgltf` is fast, modern C++ glTF 2.0 parsing without Assimp's dependency bloat; `meshoptimizer` directly builds Nanite-style meshlets, LODs, and vertex cache optimizations; `libktx` + `tinyexr` cover BC7/ASTC GPU textures and HDR EXR AOV output. |
| **8a. Procedural CSG / Mesh Lint** | **elalish/manifold** v3.5.5 (정적, 직렬, 바인딩·Clipper2 제외) | Apache-2.0 | CGAL (GPL/상용), libigl+Cork, OpenVDB | 결과가 항상 2-매니폴드인 견고한 불리언, `MinGap`·`RayCast`·`Volume`·`Decompose`로 부품 간 관통·간극·두께·분리 검사를 한 라이브러리에서 해결. 실험 D(`docs/experiments/exp_d_manifold_lint/REPORT.md`)에서 도입. |
| **9. Physics** | **Jolt Physics** (v5.6.0, 항목 194: 관절·접촉 임펄스·CCD를 `yr_physics` API로 노출, 1인칭 상호작용은 `yr_physics_interact`) | MIT | PhysX 5, Bullet 3 | Industry-proven multicore deterministic rigid body, character controller, and query engine with clean CMake support and no heavy SDK runtime dependencies. |
| **9a. Navigation / Crowd** | **recastnavigation** v1.6.0 (Recast·Detour, 정적) + **snape/RVO2** v2.0.2 (ORCA, 정적) | zlib / Apache-2.0 | DetourTileCache, DetourCrowd 단독, 자체 격자 A* | 항목 196. 타일 NavMesh를 문·장애물이 바뀐 타일만 다시 굽고(문 1개 2타일 1.5~2.1 ms, 전체 재빌드 9~10 ms), 회피는 ORCA가 48명 링 교환에서 겹침 0(DetourCrowd 7,784쌍·스텝). DetourCrowd는 비교 모드로만 남김. `yr_navigation`(L1) 안에 PRIVATE로 숨긴다. |
| **10. Skeletal Animation** | **ozz-animation** | MIT | Assimp skinning, custom | Renderer-agnostic SIMD job-based skeleton sampling/blending (`SamplingJob`, `BlendingJob`, `LocalToModelJob`) with offline `gltf2ozz` pipeline. |
| **11. Audio** | **miniaudio** | MIT-0 / Unlicense | FMOD, Wwise, SoLoud | Single-header/pure-C, zero external SDK licensing restrictions, built-in 3D spatialization and node-based DSP graph. Phase G3-b: 0.11.26 behind `IAudioBackend`; Steam Audio 4.8.1 (Apache-2.0, built from source without Intel IPP) is an optional HRTF / reverb renderer (`YR_ENABLE_STEAM_AUDIO`, off). |
| **12. Telemetry / Testing / Visual Diff** | **spdlog** + **Catch2 v3** + **NVIDIA FLIP** + **Dear ImGui / ImGuizmo** (+ optional **Tracy**) | MIT / BSL-1.0 / BSD-3 | fmtlog, doctest, SSIM-only, raw Win32 | `Catch2` gives fast CTest integration; `NVIDIA FLIP` measures human-perceived rendering regression differences (far superior to raw PSNR/MSE for TAA/RT/lighting); `Dear ImGui` (docking, FreeType 2.13.3 정적 링크 — FTL 라이선스 선택, 컬러 이모지 렌더링용) + `ImGuizmo` enable rapid live viewport tooling. |
| **12a. Profiler (선택)** | **wolfpld/tracy** v0.12.2 (`-DYR_ENABLE_TRACY=ON`일 때만, TRACY_ON_DEMAND) | BSD-3-Clause | Optick, Superluminal(상용), 자체 Chrome trace만 | 항목 180. 기본 계측은 자체 경량 구역(`yunreal/core/profile.hpp`, Chrome trace + 구역별 힙 수)이고, 같은 구역 정보를 실시간 뷰어로 보고 싶을 때만 Tracy 백엔드를 켠다. 기본 빌드에는 들어가지 않는다. |
| **13. Dependency Manager** | **CPM.cmake** + shared `CPM_SOURCE_CACHE` | MIT | `vcpkg`, Git submodules | Zero global machine lock-in; pinning exact Git tags + local cache (`%LOCALAPPDATA%/YunReal/cpm-cache`) lets multiple Orca Git worktrees configure in seconds offline/cached. |

## Consequences

- Engine modules stay decoupled behind YunReal interfaces (`yr_core`, `yr_ecs`, `yr_rhi`, `yr_asset`, `yr_ai_bridge`) so swapping any backend library affects at most one module.
- Third-party exceptions stay enabled (`/EHsc`) at the compiler level so `Catch2`, `Glaze`, `Taskflow`, `fastgltf`, and `spdlog` work cleanly, while YunReal public engine APIs return `yr::Result<T>` (`std::expected<T, yr::Error>`) and do not throw.
