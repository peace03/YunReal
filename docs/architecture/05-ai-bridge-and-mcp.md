# 05. AI Bridge, Headless AOV Capture & MCP Protocol

`yr_ai_bridge` makes YunReal **observable, measurable, and deterministically testable** by AI agents without requiring human GUI clicks.

## 1. Dual Transport, Single Protocol
Both `yunreal_cli --mcp` (stdio JSON-RPC 2.0) and a running `yunreal_editor` / `yunreal_player` (local IPC/stdio pipe) dispatch into the exact same `yr::ai_bridge::IMcpToolRegistry`.

## 2. Core MCP Tools (Validated by `schemas/mcp.protocol.schema.json`)

| Tool Name | Input Highlights | Output Highlights |
| :--- | :--- | :--- |
| `scene.load` | `scene_path` | Entity count, load duration (ms), validation status |
| `scene.inspect` | Optional `query` (Flecs DSL), `entity_id` | Matching entities + JSON component snapshots |
| `scene.patch` | RFC 6902 JSON Patch array + `atomic` flag | Patched diff summary or schema/path error details |
| `render.capture_aov` | `camera_entity` or pose, `width`, `height`, `aovs[]`, `out_dir` | File paths to PNG/EXR captures + frame metrics |
| `render.profile_frame` | `frames` (warmup + sample count) | Per-pass GPU timestamps (ms), drawcalls, triangles, meshlets, VRAM MB |
| `render.compare_golden` | `candidate_path`, `golden_path`, `flip_threshold` | NVIDIA FLIP mean/max/95th error, SSIM, PSNR, `passed` boolean |
| `shader.recompile` | `shader_path` (or `"all"`) | Success or structured Slang diagnostics (`file`, `line`, `message`) |
| `script.reload` | `module_path` (or `"all"`) | Compile duration (ms), success or TypeScript/QuickJS diagnostics |
| `sim.step` | `steps`, `fixed_dt`, `seed` | Deterministic post-step entity diffs, physics contacts, console logs |

## 3. Supported AOV Channels (`yr::rhi::AovKind`)
- `Lit`: Final tonemapped LDR beauty frame
- `HdrLit`: Linear HDR scene color (EXR)
- `Albedo`: Base color buffer
- `Normal`: World-space normal visualization
- `RoughnessMetallic`: PBR surface channels (`R=AO, G=Roughness, B=Metallic`)
- `Depth`: Normalized linearized depth
- `Wireframe`: Triangle/edge overlay
- `MeshletId`: Per-meshlet false-color debug view (Phase 3)
- `Overdraw`: Pixel overdraw heatmap
- `GiIrradiance`: Indirect diffuse lighting isolation (Phase 3)
- `PhysicsColliders`: Wireframe Jolt collider overlay (Phase 3)

## 4. Visual Regression Gate
Every rendering milestone saves golden reference PNGs under `tests/visual_golden/`. CI / local verification runs headless captures and rejects regressions exceeding the configured **NVIDIA FLIP** perceptual error budget.
