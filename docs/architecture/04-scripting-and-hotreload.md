# 04. Gameplay Scripting (`TypeScript` + `QuickJS-NG`) & Hot-Reload

## 1. Execution Pipeline
1. **Authoring**: Gameplay logic lives in `scripts/*.ts` alongside scenes/prefabs.
2. **Type-Check & SDK Sync**: Engine auto-generates `sdk/ts/yunreal.d.ts` directly from reflected C++ ECS components, input bindings, math helpers, and physics/audio APIs. AI agents validate scripts immediately with `tsc --noEmit`.
3. **Bundling**: `esbuild` bundles TypeScript into a single ES2023 JavaScript module in `< 15 ms` (using persistent/daemon build or Node v24 CLI).
4. **Embedded Execution (`QuickJS-NG`)**: `yr_script` compiles/loads the bundle into an isolated `JSRuntime`/`JSContext` inside C++.
   - **Memory**: Deterministic reference counting + cycle collector eliminates unpredictable GC frame hitches.
   - **Footprint**: Pure-C QuickJS-NG adds ~300 KB and builds directly inside CMake.
   - **Sandbox & Error Isolation**: Script exceptions return structured stack traces (`{ module, line, message, stack }`) to `yr_ai_bridge` without crashing the C++ engine process.

## 2. Script Lifecycle Contract
Every script attached via `ScriptComponent { module, props }` exports standard lifecycle hooks:
```ts
import { Entity, Transform, Input, Time, Log } from "@yunreal/sdk";

export interface TurntableProps { rpm: number; }

export function onInit(self: Entity, props: TurntableProps): void {}
export function onFixedUpdate(self: Entity, dt: number, props: TurntableProps): void {}
export function onUpdate(self: Entity, dt: number, props: TurntableProps): void {}
export function onDestroy(self: Entity): void {}
```

### 2.1 입력 API (`ScriptContext`)
- `ctx.isKeyDown(key)`: 키 이름(`"w"`, `"space"`, `"left"` …, 대소문자 무시). 헤드리스는 항상 `false`.
- `ctx.getMouse()` → `{ x, y, buttons, wheelX, wheelY }`: 창 클라이언트 좌표, `buttons` 비트 1 왼쪽·2 오른쪽·4 가운데, 휠은 이번 `onUpdate`에서 보이는 노치(+y = 위/앞).
- `ctx.isMouseDown(0 | 1 | 2 | "left" | "right" | "middle")`, `ctx.getWheel()` → `{ x, y }`.
- 플레이어만 입력을 채웁니다(실제 SDL 이벤트와 `--bg-input` 주입 이벤트, 주입 제스처 중에는 주입 값 우선). 헤드리스·MCP `sim.step`은 항상 0이라 결정론적이며, 휠은 한 번의 `onUpdate`에서만 보입니다. 자세한 규칙은 `05-ai-bridge-and-mcp.md` §6.3.

## 3. State-Preserving Hot-Reload (< 30 ms)
When a `.ts` file changes (or `script.reload` is invoked via MCP):
1. `tsc` / `esbuild` validates and rebuilds the bundle. If an error occurs, the previous running script remains active and structured diagnostics are returned.
2. On success, existing script `props` and serialized `state` are preserved across context reload, and `onHotReload` / `onInit` runs seamlessly.

## 4. Native C++23 Escape Hatch
For ultra-hot inner loops (e.g., custom procedural mesh generation or 10,000-agent boids), `yr_platform::DynLib` supports hot-reloading C++23 gameplay plugins (`.dll`) through the same ECS world ABI.
