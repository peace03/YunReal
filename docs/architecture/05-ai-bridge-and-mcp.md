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

## 5. 신뢰 모델과 입력 상한
- **신뢰 모델**: MCP 전송은 로컬 stdio / 로컬 파이프만 지원하며, 접속한 에이전트를 로컬 사용자와 같은 권한으로 취급합니다. 따라서 `render.capture_aov.output_dir`, `script.reload.module_path`, `scene.patch.scene_path`, `render.compare_golden`의 경로 인자에는 루트 디렉터리 제한을 두지 않습니다. 원격 전송을 추가할 때는 이 경로 인자들에 허용 루트 검사를 먼저 도입해야 합니다.
- **AOV 파일명**: 출력 파일명은 알려진 AOV 이름에서만 만들어지므로 경로 조작이 불가능합니다.
- **작업량 상한**: 도구는 호출 스레드(에디터 UI 포함)에서 동기 실행되므로 `sim.step.steps` ≤ 10000, `render.profile_frame.frames` / `render.capture_aov.frames` ≤ 600, 캡처 해상도는 축당 ≤ 8192로 제한합니다. 초과 요청은 `InvalidArgument`로 거부됩니다.
- **해상도 복원**: `render.capture_aov`가 요청한 해상도는 캡처 동안에만 적용되며, 종료 시 라이브 렌더 해상도로 복원됩니다.
- **결정론**: `sim.step.seed`와 씬 `settings.seed`는 스크립트의 `Math.random`을 결정론적 PRNG(sfc32)로 시드합니다. seed가 바뀔 때만 재시드하므로 연속된 `sim.step` 호출은 하나의 난수열을 이어 씁니다.
