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

### 2.2 입력 액션 API (`ctx.input`, ECR-U02)
- 플레이어가 키·마우스·게임패드 원시 이벤트를 `platform::InputActionSystem`에 넣고, 스크립트는 이름 붙은 액션으로 읽습니다. 엣지(`actionPressed`)와 델타는 `step_update` 끝(`end_step`)에서 소비되어 시뮬레이션 스텝당 한 번만 보입니다.
- `define(context, { name: { kind?: "button" | "axis" | "delta", bindings } })`로 기본 바인딩을 등록합니다(재등록해도 같은 결과, 저장된 사용자 리바인딩이 위에 덮임). 바인딩 문자열: `key:w`, `key:shift`, `mouse:left`, `mouse:x`, `pad:a`, `pad:righttrigger`, `pad:leftx+`, 앞의 `-`는 축 반전.
- `setContext("movement" | "ui" | "photo")`(하나만 활성), `action`, `actionPressed`, `actionAxis`, `lastInputDevice()` → `"keyboard_mouse" | "gamepad"`, `bindingsOf`(프롬프트 표시용).
- `startRebind(context, name, replace?)`: 다음 키·버튼 하나를 캡처하고 `input.bindings` 설정에 저장합니다. Escape는 취소이며, 리바인딩 중 Escape는 플레이어를 닫지 않습니다. `isRebinding()`, `resetBindings()`(저장된 리바인딩 삭제).
- `rumble(low, high, ms)`: 마지막으로 쓴 패드를 진동합니다(모터 [0, 1], 최대 10000 ms).
- `ctx.getMouse().dx/dy`는 원시값을 유지하고, 감도·Y 반전은 `delta` 액션에만 적용됩니다.
- 헤드리스·MCP는 입력이 없으므로 `false` / `0` / `"keyboard_mouse"`입니다.

### 2.2.1 컨텍스트 스택·트리거·모디파이어 (항목 234, C++)

- `InputActionSystem::push_context(name, priority, block_lower)` / `pop_context(name)`: `set_context`의 기본 컨텍스트 위에 계층을 쌓습니다. 우선순위는 `platform::input_priority`의 `kUi`(30) > `kCutscene`(20) > `kVehicle`(10) > `kMovement`(0)이고, 같은 값이면 나중에 push한 쪽이 이깁니다. 먼저 `define(name, …)`으로 액션을 등록해야 합니다.
- 액션 이름은 그 이름을 정의한 가장 높은 계층에서 해석합니다. 상위 계층이 쓴 바인딩은 하위 계층에서 가려집니다. `block_lower = true`(모달 UI)면 아래 계층 전체가 꺼집니다. push·pop 때 누르고 있던 버튼은 한 번 떼야 다시 동작합니다.
- `ActionDef::trigger`: `Down`(기본)·`Tap`·`Hold`·`DoubleTap`, `trigger_s`(0이면 0.2 / 0.5 / 0.3 s). 시간은 시뮬레이션 스텝(`settings.step_dt`)으로 재며, 완료된 다음 스텝에서 `action_pressed`가 참입니다.
- 바인딩 `"A&B"`는 코드(chord)입니다. 코드 구성 키를 따로 쓰는 액션은 막지 않습니다.
- 모디파이어: `ActionKind::Axis2` + 바인딩 접미사 `>y`(swizzle, 예: `"key:w>y"`), `curve`(감도 곡선 `sign(v)·|v|^curve`, Axis/Axis2), `scale`. 2D 값은 `action_axis2`.

- 컷신(항목 239): 런타임이 `sequence` 층(우선순위 20, 차단)을 올리고 내립니다. 플레이어는 그동안 원시 키·마우스 이동·상호작용 입력도 비웁니다. 컷신 위에서 조작해야 하는 연출 도구는 자기 층을 20보다 높게 올립니다(`samples/skyline42/scripts/director.luau`는 25).

### 2.3 세이브·설정 API (`ctx.save`, `ctx.settings`, ECR-U07)
- 저장 위치: `%LOCALAPPDATA%/<project name>/saves/<slot>.sav.json`, `settings.json`. 테스트는 `YR_USER_DATA_DIR`로 루트를 바꿉니다. 프로젝트 이름과 슬롯은 `^[A-Za-z0-9_-]{1,64}$`이고 예약 장치명은 거부합니다.
- 연결 조건: 매니페스트 `name`이 유효하고 창 모드이거나, 헤드리스에서 `YR_USER_DATA_DIR`가 있을 때만 연결합니다. `--scene` 단독 실행, 일반 헤드리스, MCP는 연결하지 않아 결정론을 지킵니다(`write` → `false`, `read` → `undefined`, `get` → 기본값).
- `save.write(slot, data, { version? })`: JSON을 원자적으로 기록합니다(임시 파일 → flush → 검증된 기존 파일 `.bak` → 교체). 동기식이므로 체크포인트·메뉴에서만 호출하고 `onUpdate` 매 프레임 저장은 금지합니다(훅 제한 250 ms).
- `save.read(slot, { version?, migrate? })`: 낮은 버전은 `migrate(data, from)`를 한 번 거칩니다. 요청보다 높은 버전은 `RangeError`를 던지고 파일은 그대로 둡니다("세이브 없음"으로 오해해 덮어쓰는 일을 막기 위함).
- `settings.get(key, fallback)`(저장값 타입이 다르면 `fallback`), `settings.set(key, value)`. 엔진이 쓰는 키는 범위를 검사합니다.
  - 즉시 반영: `input.mouse_sensitivity`, `input.gamepad_sensitivity`(0.01–100), `input.invert_y`, `input.bindings`, `audio.master_volume`(0–1, `AudioEngine::set_master_volume`).
  - 다음 실행 시 창 생성 전 반영: `video.width`, `video.height`(16–16384, CLI `--width`/`--height`가 우선). `video.preset`은 저장만 합니다.

### 2.4 종료 제어
- 기본적으로 Escape는 플레이어를 닫습니다. `ctx.setQuitOnEscape(false)`를 호출하면 Escape는 일반 키(`isKeyDown("escape")`, `key:escape`)가 되고, 게임이 `ctx.quit()`으로 직접 종료해야 합니다. `ctx.quit()`은 현재 프레임 뒤 정상 종료합니다.

### 2.5 렌더 카운터 (`ctx.getFoliageStats()`, ECR-G03)

- `ctx.getFoliageStats()`는 식생 카운터를 돌려줍니다. 헤드리스에서도 동작합니다.
- 인스턴스 카운터(`totalInstances`~`shadowCasters`)는 마지막으로 완료된 GPU 리드백 값이라 수 프레임 늦습니다(GPU 완료 시점에 따라 다름). `drawCalls`·`shadowDrawCalls`는 마지막으로 기록한 프레임의 CPU 집계입니다. 그래서 한 번의 호출 안에서도 두 값의 기준 프레임이 다를 수 있습니다.
- 값은 렌더 프레임이 끝날 때마다 갱신됩니다. 씬을 로드한 직후 첫 `onUpdate`에서는 이전 씬의 값이 보입니다.
- 필드: `valid`, `totalInstances`, `visibleInstances`, `culledInstances`(= total - visible), `lod0Instances`·`lod1Instances`·`impostorInstances`(페이드 구간은 두 번 셈), `phase1Rejected`, `phase2Recovered`, `shadowCasters`, `drawCalls`(G-Buffer 간접 드로, 두 페이즈 합), `shadowDrawCalls`(모든 캐스케이드 합).
- 식생이 그려지지 않거나(데이터 없음, 인스턴스 0, 숨김) 현재 인스턴스 데이터의 카운터를 아직 읽어 오지 못했으면 `valid`가 `false`이고 나머지는 0입니다. 씬 전환이나 재빌드로 인스턴스 데이터가 바뀌면 카운터가 초기화됩니다.
- 같은 값이 헤드리스 `frame_report.json`의 `foliage` 객체(`snake_case` 필드, `lod0_instances`·`draw_calls` 등)에도 기록됩니다.

### 2.6 Luau 게임플레이 시스템(항목 234, 선택 기능)

TypeScript(2.1~2.5)와 별개로, `yunreal_player --play <file.luau>`를 줄 때만 켜지는 창 모드 전용 시스템입니다(`script::LuauSystem`).

- 계약: `return { entities = {...}, init(state, yr), update(yr, batch, state, dt) }`. 시뮬레이션 스텝마다 한 번만 부릅니다.
- 배치: `batch.n`, `batch.pos`(엔티티당 f32 3개), `batch.yaw`(f32, 도), `batch.alive`(u8) 버퍼(SoA). 바뀐 `pos`/`yaw`만 `Transform`에 씁니다.
- `yr`: `down/pressed/axis/axis2/hold/device`(`hold`는 Hold 트리거의 충전 0~1), `define/push_context/pop_context`, `call(tool, params)`, `hud(id, text, x, y, size, r, g, b)`(세로 720 픽셀 기준, 창 높이에 맞춰 커짐), `log`.
- `yr.render`: `set_style_preset(name, options?)`, `get_style_preset()`, `set_projection(mode, options?)`. 같은 이름의 도구를 부르는 줄임 표기이고 `options`는 도구 매개변수입니다. 예: `yr.render.set_style_preset("pixel_art", {pixel_height = 270})`, `yr.render.set_projection("isometric", {target = "Hero", ortho_height_m = 12})`. 실패하면 `nil, 메시지`.
- `yr.camera`: `rig(options?)`, `impulse(options?)`, `optics(options?)`. 도구 `camera.rig`, `camera.impulse`, `camera.optics`의 줄임 표기입니다. 예: `yr.camera.impulse({trauma = 0.5, from = {x, y, z}})`, `yr.camera.optics({focal_mm = 85, f_stop = 1.8, focus_entity = "Hero", focus_pull_s = 1.2})`. 멀미 방지 설정(`camera.comfort`)은 플레이어의 것이라 여기에 두지 않았습니다.
- `yr.call` 허용 목록: `character.drive`·`character.status`·`forensics.scan`·`forensics.timeline`·`forensics.break`·`narrative.act`·`narrative.status`·`camera.director`·`camera.status`·`camera.look`·`physics.raycast`·`surface_fx.set`·`screen_fx.set`·`screen_fx.shockwave`·`screen_fx.transition`·`render.set_style_preset`·`render.get_style_preset`·`camera.set_projection`, 플레이어 전용 `game.ending{id, params}`(`--frontend-ui`의 엔딩 화면, 결과 `shown`)·`game.subtitle{key, seconds}`(자막 설정을 따름).
- 샌드박스: 파일·OS·`require` 없음, 라이브러리와 전역 읽기 전용, 메모리 32 MB, 호출당 50 ms(엔진 도구 시간 제외).
- 핫스왑: 파일을 저장하면 0.5 s 안에 다시 읽습니다. `state`는 JSON 왕복으로 새 코드에 넘기므로 불리언·수·문자열·테이블만 둡니다(아니면 교체를 거부하고 이전 코드를 유지). `init`은 처음 한 번만 부릅니다.
- 저장본에서 시작(Phase G1.5): `LuauSystem::restore_state(json)`을 첫 `load` 전에 부르면 `init` 대신 `restored(state, yr)`를 부릅니다. 저장 슬롯은 장면 델타와 스크립트 `state`를 함께 보관합니다.
- `--play` + `--frontend-ui`: 타이틀 → 저장/불러오기 → 로딩 → 플레이 → 일시정지 → 설정 → 엔딩 → 타이틀을 한 프로세스에서 돕니다. 스크립트가 올린 컨텍스트 층은 일시정지·포커스 이탈 뒤 그대로 복원됩니다. 문구는 스크립트 옆 `<이름>.strings.json`입니다.
- `--input-bindings <json>`: `{"<context>":{"<action>":["key:f", ...]}}` 리바인딩. `--virtual-pad <txt>`: SDL 가상 게임패드 QA 드라이버(메뉴·로딩 포함).

## 3. State-Preserving Hot-Reload (< 30 ms)
When a `.ts` file changes (or `script.reload` is invoked via MCP):
1. `tsc` / `esbuild` validates and rebuilds the bundle. If an error occurs, the previous running script remains active and structured diagnostics are returned.
2. On success, existing script `props` and serialized `state` are preserved across context reload, and `onHotReload` / `onInit` runs seamlessly.

### 3.1 에셋 핫 리로드 (Phase G2-b, 기본 꺼짐)

`yunreal_player --hot-reload <50~150 ms>`(`RuntimeConfig::asset_hot_reload_debounce_ms`)를 주면 `engine/hot_reload`가 셰이더(include 의존성 포함)·텍스처·재질·Luau·UI 문구·대사 그래프를 감시한다. 워커에서 컴파일·디코드하고 프레임 경계에서 교체하며, 오류가 있으면 마지막 정상본을 유지하고 진단을 띄운다. 새 리소스 종류는 `EngineRuntime::hot_reloader()`에 `set_group` + `set_node`로 등록한다. 사용법·측정·한계: `docs/experiments/phase_g2b/`.

## 4. Native C++23 Escape Hatch
For ultra-hot inner loops (e.g., custom procedural mesh generation or 10,000-agent boids), `yr_platform::DynLib` supports hot-reloading C++23 gameplay plugins (`.dll`) through the same ECS world ABI.
