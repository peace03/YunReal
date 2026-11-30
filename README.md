# YunReal Engine

**AI-Native, AAA-Quality C++23 & TypeScript Game Engine.**

YunReal is architected from the ground up so AI coding agents and human developers can read, author, modify, render, profile, and visually verify AAA 3D scenes with minimal friction.

## Core Pillars

1. **Single Canonical Text Source of Truth**: Scenes (`.yun.scene.json`), prefabs (`.yun.prefab.json`), materials (`.yun.mat.json`), and render graphs (`.yun.rdg.json`) are schema-validated UTF-8 JSON edited cleanly via RFC 6902 JSON Patch.
2. **AI Closed-Loop Runtime (`yr_ai_bridge`)**: Built-in headless offscreen GPU renderer, multi-AOV capture (`lit`, `albedo`, `normal`, `depth`, `wireframe`, `meshlet_id`, `overdraw`), Vulkan GPU pass timestamp profiler, deterministic simulation stepping, NVIDIA FLIP perceptual diff, and MCP / JSON-RPC server.
3. **Clean C++23 Core**: Zero UHT/macro bloat, `std::expected` (`yr::Result<T>`) error handling, generational handles, flat data-oriented ECS (`Flecs`), and zero-macro compile-time reflection + JSON Schema generation (`Glaze`).
4. **Modern GPU-Driven Renderer (`yr_rhi` + `yr_render` + Slang)**: Thin `yr_rhi` facade backed by NVIDIA `NVRHI` + `vk-bootstrap` (Vulkan 1.4 / DX12), Slang shaders with SPIR-V/DXIL output and reflection, declarative render graph, scaling from Deferred PBR/IBL/CSM/GTAO/Volumetrics to Nanite-style Meshlets and Hardware Ray Tracing (`VK_KHR_ray_query`).
5. **Sub-30ms Hot-Reload Scripting (`yr_script`)**: TypeScript (`tsc` + `esbuild`) running inside embedded `QuickJS-NG` with auto-generated `@yunreal/sdk` `.d.ts` bindings.

## Quick Build & Test (Windows MSVC 2026 + Ninja)

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```

## Documentation

- [Architecture Overview](docs/architecture/00-overview.md)
- [ADR 0001: Open-Source Library Stack](docs/adr/0001-library-stack.md)
- [C++23 Standards](docs/architecture/01-cpp23-standards.md)
- [RHI & Render Graph](docs/architecture/02-rhi-and-render-graph.md)
- [ECS & Scene Schema](docs/architecture/03-ecs-and-scene-schema.md)
- [Scripting & Hot-Reload](docs/architecture/04-scripting-and-hotreload.md)
- [AI Bridge & MCP](docs/architecture/05-ai-bridge-and-mcp.md)
- [Orca Orchestration DAG](docs/architecture/06-orchestration-dag.md)
