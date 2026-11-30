# 06. Orca Orchestration Task DAG & Cross-Agent Review Plan

YunReal modules are partitioned so up to **4 Orca workers** execute simultaneously in isolated Git worktrees (`--worktree new-child`) with **zero shared file write conflicts**.

## Ownership Rule
- Each Phase worker edits ONLY its assigned directories (`engine/<module>/`, `shaders/<subdir>/`, `tests/unit/<module>/`).
- Public contract headers (`engine/*/include/yunreal/...`) and root build files (`CMakeLists.txt`, `cmake/`) are owned by the **Coordinator** (edited during Integration Gates or explicitly unlocked in a task spec).

## Phase 1: Foundation Slice (Milestone 1 — Headless PBR + AOV + MCP)
After Phase 0 completes:
- **Worker 1 (`w1-core-ecs`, `antigravity`)**: Complete `yr_core` (VFS, memory arenas, profiling helpers) & `yr_ecs` (full Flecs system scheduler, JSON scene loader/saver, RFC 6902 validation). Owns: `engine/core/src/`, `engine/ecs/src/`, `tests/unit/core_ecs/`.
- **Worker 2 (`w1-rhi-vk`, `antigravity`)**: Implement `yr_platform` (SDL3 window + headless mode + file watch) and `yr_rhi` (`vk-bootstrap` + `NVRHI` Vulkan 1.4 device, swapchain, staging readback, timestamp queries). Owns: `engine/platform/src/`, `engine/rhi/src/`, `tests/unit/rhi/`.
- **Worker 3 (`w1-asset-slang`, `antigravity`)**: Implement `yr_asset` (`libslang` compiler + reflection, `fastgltf` loader, `meshoptimizer` optimization, `stb`/`tinyexr` image I/O) and Tier-1 `shaders/passes/pbr_forward_or_gbuffer.slang`. Owns: `engine/asset/src/`, `shaders/`, `tests/unit/asset/`.
- **Worker 4 (`w1-ai-bridge`, `antigravity`)**: Implement `yr_ai_bridge` (MCP stdio server, JSON-RPC router, `scene.inspect`/`patch`, `render.capture_aov`, `render.profile_frame`) & `apps/yunreal_cli`. Owns: `engine/ai_bridge/src/`, `apps/yunreal_cli/`, `tests/unit/ai_bridge/`.
- **Integration Gate 1 + Cross-Agent Review**:
  - Coordinator integrates all 4 worktrees into `main`, builds `yunreal_cli` + `yunreal_player`, and runs headless PBR helmet capture (`samples/01_pbr_gallery/`).
  - Dispatch **Cross-Review Workers** (`claude` for architecture/C++23 lifetime/ABI & `codex` for Vulkan synchronization/NVRHI barrier/memory safety review) before sealing Milestone 1.

## Phase 2: AAA PBR + RDG + Scripting (4 Parallel Workers)
- `w2-rdg`: `yr_render` Declarative Render Graph (`.yun.rdg.json` loader, transient VRAM aliasing, barrier planner).
- `w2-pbr-lighting`: Deferred PBR G-Buffer, IBL baker, CSM + PCSS, GTAO.
- `w2-postfx-sky`: Procedural Sky, Froxel Volumetric Fog, TAA, Bloom, AgX tonemapping, NVIDIA FLIP visual diff runner.
- `w2-scene-script`: `yr_scene` Prefab `IsA` + hot-watch, `yr_script` (`QuickJS-NG` + `esbuild` + `@yunreal/sdk` `.d.ts` generator).
- **Integration Gate 2 + Cross-Review (`claude` / `codex`)**: Sponza 60+ FPS on RTX 3060 Ti + <30ms TS reload + FLIP regression pass.

## Phase 3: Next-Gen AAA Subsystems (4 Parallel Workers)
- `w3-meshlets`: Meshlets + GPU Hi-Z Culling + `VK_EXT_mesh_shader`.
- `w3-rt-gi`: `VK_KHR_ray_query` BLAS/TLAS + RT Shadows, Reflections & Hybrid Diffuse GI.
- `w3-physics-audio`: `yr_physics` (Jolt Physics) + `yr_audio` (`miniaudio` 3D).
- `w3-anim-vfx`: `yr_animation` (`ozz-animation` + `gltf2ozz`) + GPU particle compute pass.
- **Integration Gate 3 + Cross-Review (`claude` / `codex`)**: Next-Gen RT + Physics + Animation integrated verification.

## Phase 4: Editor & Playable Vertical Slice
- `apps/yunreal_editor` (Dear ImGui docking + ImGuizmo connected to `yr_ai_bridge`) + `samples/03_vertical_slice` authored using YunReal's MCP + TypeScript loop.
