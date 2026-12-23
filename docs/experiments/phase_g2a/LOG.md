# Phase G2-a 기록 — 희소 델타 중첩 프리팹(`engine/prefab`) + 경량 인게임 편집·디버그 오버레이(`engine/editor_overlay`)

- 기준 커밋: `origin/main` (`50be8e4`, Phase G1.5 `2b6619d` 포함).
- 한계·미달: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- `perf_gate` 원본 로그: [`results/perf_gate.txt`](results/perf_gate.txt).
- 시각 검증 캡처:
  - 포트폴리오용 대표 JPG 4종: [`shots/`](shots/)
  - 오너 보관 원본 PNG 5종(삭제 금지): `%LOCALAPPDATA%\YunReal\phase_g2_shots\g2a_*.png`
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 19.51(`windows-msvc-release`·`windows-msvc-debug`), Vulkan SDK 1.4.363.1 검증 레이어 활성.

## 요약 및 가드레일 판정

| 항목 | 판정 | 핵심 수치·결과 |
| :--- | :--- | :--- |
| 서드파티 버전·라이선스 확인 | 통과(허용 라이선스) | `ocornut/imgui` **`v1.93.1-docking`** (**MIT**, 2026-11-26 릴리스) / `BrutPitt/imGuIZMO.quat` **`v4.0`** (**BSD 2-Clause**, 커밋 `f0328f07`, MIT가 아닌 BSD-2-Clause임을 확인·보고). `THIRD_PARTY_LICENSES.md` 갱신 및 `third_party_licenses_check` PASS |
| `engine/prefab` (`yr_prefab`, Layer 2) | 채택 | 희소 오버라이드 중첩 프리팹(원본 GUID + 변경된 RFC 6901 속성 경로만 저장, 원본과 같은 값 자동 가지치기), 128비트 안정 엔티티 ID·`flecs::entity` 핸들 유지, 다단계 중첩 프리팹 원본 수정 자동 전파, Undo/Redo(Do/Undo/Merge·트랜잭션) + 검증 가능 JSON 스키마 2종(`yun.prefab.sparse.schema.json`, `yun.edit_command.schema.json`). `yr_prefab_tests` **90/90 어서션 통과** |
| `engine/editor_overlay` (`yr_editor_overlay`, Layer 4) | 채택 | Dear ImGui 1.93.1 + `imGuIZMO.quat v4.0`, 3D 변환(이동·회전·스케일)·바운즈(6면 핸들) 기즈모, 화면 공간 확장 디버그 라인 배처(Jolt 물리·Recast NavMesh·광원·바운즈 + **하드웨어 Reversed-Z 깊이 테스트 ON/X-Ray OFF 토글**), F3-A 서브시스템 인스펙터 플러그인 패널(8종 서브시스템·92개 속성 실시간 조회·수정·Undo 연동). `yr_editor_overlay_tests` **77/77 어서션 통과** |
| 기본 꺼짐 0비용·0픽셀 | 통과 | 기본 꺼짐 시 ImGui 컨텍스트 미생성·셰이더/파이프라인 0개·`RGBA8` **0픽셀 차이**(바이트 동일). `yunreal_player --headless` `arena`·`skyline42` 결정론 `same_bytes=True` |
| `perf_gate` (1080p, 3회 중앙값) | **5/5 PASS** | `pathd_d12_player` p50 **7.58 ms** (≤ 15.0), `pathd_d12_review_cam` p50 **7.16 ms**, `ms1_coast` **5.70 ms**, `ms1_canyon` **1.97 ms**, `ms1_meadow` **2.59 ms**, `pipelines_steady 0`, `hitch_pct 0.00%`, `validation_errors 0` |
| 디버그 전체 시험 & 경고 | **1,048/1,048 통과** | 디버그 전체 `ctest` **1,048/1,048 PASS**(지형 G-Buffer 2.0 ms 포함), `/W4 /WX` 경고 **0**, Vulkan 검증 오류 **0** |

## 1. 서드파티 버전·라이선스 실사

- **Dear ImGui (`ocornut/imgui`)**: GitHub 최신 릴리스 확인 결과 **`v1.93.1`** (`v1.93.1-docking`, 2026-11-26, **MIT License**). 기존 `v1.91.9-docking`에서 `v1.93.1-docking`으로 업그레이드하고, ImGui 1.92+/1.93 font API 변경(`FontBuilderFlags` → `FontLoaderFlags`, `ImFont::FindGlyphNoFallback` → `ImFont::GetFontBaked(size)->FindGlyphNoFallback`, `AddCustomRectFontGlyphForSize`·`ImFontAtlasRect`)에 맞춰 `yunreal_editor`, `yunreal_player`, `yr_editor_tests`를 마이그레이션했다(`yr_editor_tests` 2,732 assertions 전원 통과).
- **imGuIZMO.quat (`BrutPitt/imGuIZMO.quat`)**: GitHub 최신 릴리스 확인 결과 **`v4.0`** (커밋 `f0328f070263c4e7f945e912319457db8e883ca2`, 2025-03-17). **실제 라이선스는 MIT가 아니라 BSD 2-Clause License** (`Copyright (c) 2018-2024 Michele Morrone`)이다. BSD-2-Clause는 프로젝트 허용 라이선스 범위(MIT/BSD/Apache-2.0/zlib)에 부합하므로 `THIRD_PARTY_LICENSES.md`에 전문을 고지하고 `yr_editor_overlay`에 정적으로 링크했다(샘플 에셋 미포함).

## 2. 구현 구성

### 2.1 희소 델타 중첩 프리팹 & Undo/Redo (`engine/prefab`, Layer 2)
- `engine/prefab/include/yunreal/prefab/prefab_types.hpp` / `src/prefab_guid.cpp`: 128비트 결정론적 `StableGuid`(FNV-1a + SplitMix64), `PrefabAsset`·`PrefabNode`·`PrefabInstanceDesc`·`PropertyOverride`·`EditCommand`·`EditHistoryDocument` C++23 애그리게이트 구조체(Glaze 자동 직렬화).
- `engine/prefab/include/yunreal/prefab/prefab_registry.hpp` / `src/prefab_registry.cpp` / `src/prefab_ecs_sync.cpp`:
  - **희소 저장**: 인스턴스는 `source_prefab_guid`와 변경된 RFC 6901 JSON Pointer(`property_path`) 목록만 보관한다. 원본 값과 동일한 값으로 되돌리면 오버라이드를 자동 삭제해 희소성을 유지한다.
  - **중첩 프리팹 및 순환 감지**: `base_prefab_guid`(변형 상속)와 `nested_prefab_guid`(자식 프리팹 중첩, 최대 깊이 32) 및 `nested_overrides`를 지원하며, 등록 시 순환 참조를 거부한다.
  - **안정 엔티티 ID & 원본 수정 전파**: `(instance_guid, target_node_path)`에서 안정 엔티티 ID와 128비트 GUID를 파생하고, `sync_instance_to_world()`가 기존 `flecs::entity` 핸들을 그대로 유지한 채 제자리 갱신한다. `edit_source_property()` / `propagate_source_edit()`는 중첩 프리팹까지 추이적으로 전파하되, 인스턴스가 오버라이드한 필드는 보존한다. `revert_instance_override()`, `apply_override_to_source()`, `diff_sparse_overrides()`를 제공한다.
- `engine/prefab/include/yunreal/prefab/command_stack.hpp` / `src/command_stack.cpp`:
  - **Do / Undo / Redo / Merge**: `merge_key`와 `merge_window_ms`(기본 500 ms)가 일치하는 연속 기즈모 드래그·슬라이더 조작을 단일 Undo 항목으로 병합(원본 `before_json` 유지, 최신 `after_json` 갱신)한다.
  - **원자적 롤백 & 복합 트랜잭션**: 다중 `EditOp` 실행·Undo 중 실패 시 이미 적용된 연산을 역순 롤백하며, `begin_transaction()` / `commit_transaction()` / `abort_transaction()`을 제공한다.
  - **공용 실행기(`make_world_edit_executor`)**: 라이브 `ecs::World`, `PrefabRegistry`, F3-A `SubsystemInspector`를 단일 실행기로 묶어 사람의 UI 조작과 AI/MCP 도구가 동일한 Undo/Redo 스택을 공유한다.
- `engine/prefab/include/yunreal/prefab/schema_validator.hpp` / `src/schema_validator.cpp` + `schemas/yun.prefab.sparse.schema.json` + `schemas/yun.edit_command.schema.json`: JSON Schema Draft 2020-12 문서 및 C++ 구조·포인터·GUID·열거형 검증기(`validate_prefab_json`, `validate_edit_command_json`)와 무손실 이력 JSON 왕복(`export_history_json` / `import_history_json`).

### 2.2 경량 인게임 편집·디버그 오버레이 (`engine/editor_overlay`, Layer 4)
- **기본 꺼짐 0비용**: `EditorOverlay`는 기본 `enabled = false`로 시작하며, 켜기 전까지 ImGui 컨텍스트·셰이더·파이프라인·버퍼를 전혀 생성하지 않는다.
- **디버그 라인 배처 + 하드웨어 깊이 테스트 토글** (`debug_line_batcher.*`, `debug_line_renderer.cpp`, `shaders/editor/debug_lines.slang`):
  - `StructuredBuffer<DebugLineGpu>`에서 선분당 6정점(화면 공간 확장 쿼드, `TriangleList`)으로 그려 Vulkan `wideLines` 없이도 선 두께 조절이 가능하고 카메라 근평면 클리핑을 수행한다.
  - 씬의 실제 **Reversed-Z `D32_FLOAT` 깊이 버퍼**(`CompareOp::GreaterOrEqual`, `depth_write = false`)와 대조하는 패스와 X-Ray(깊이 테스트 끔) 패스를 분리해 `G` 키 또는 체크박스로 즉시 전환할 수 있다.
  - 내장 수집기: Jolt 물리 콜라이더(정적 초록·동적 주황·키네마틱 청록·트리거 노랑), Recast/Detour NavMesh 보행 폴리곤, 방향광/점광 범위 구·광선, 선택 엔티티 바운즈.
- **변환·바운즈 기즈모 & `imGuIZMO.quat v4.0`** (`gizmo_controller.*`):
  - 3D 뷰포트에서 엔티티 레이 피킹, 이동(`W`)·회전(`E`)·스케일(`R`) 축/링 기즈모, 6면(`±X/±Y/±Z`) 바운즈 리사이즈 기즈모(`B`) 드래그 + 스냅(`Ctrl`), 드래그 전체를 1개 Undo 항목으로 병합.
  - `Transform & Gizmo` 패널 안에 `BrutPitt/imGuIZMO.quat v4.0` 3D 쿼터니언 트랙볼(`ImGui::gizmo3D`)을 내장해 엔티티 회전 및 방향광 벡터를 실시간 조작하고 `CommandStack`에 기록.
- **플러그인 패널 구조 & F3-A 서브시스템 인스펙터 연동** (`overlay_panel.hpp`, `overlay_panels.cpp`):
  - `IOverlayPanel` 인터페이스로 외부 모듈이 패널을 등록할 수 있으며, 기본 패널 5종(`Scene & Sparse Prefabs`, `Transform & Gizmo`, `Debug Lines`, `Undo / Redo History`, **`F3-A Subsystem Inspector`**)을 제공한다.
  - `F3-A Subsystem Inspector` 패널은 `yr::inspector::SubsystemInspector`에 직접 플러그인되어 8종 서브시스템(92개 속성)을 실시간 필터링·수정하며, 수정 시 `set_subsystem_property`로 Undo/Redo 스택에 기록한다. 패널이 닫혀 있으면 F3-A 스냅샷을 호출하지 않는다.

### 2.3 런타임 MCP 및 플레이어 연동
- `engine/runtime/src/runtime_prefab_edit.cpp`: 지연 생성 `PrefabEditRuntime`과 MCP 도구 9종 등록 — `prefab.register`, `prefab.instantiate`, `prefab.override`, `prefab.source_edit`, `prefab.inspect`, `edit.apply`, `edit.undo`, `edit.redo`, `edit.history`.
- `apps/yunreal_player`: `--edit-overlay` CLI 옵션(기본 꺼짐) 및 실행 중 `F1` 토글 연동.

## 3. 실측 성능(`perf_gate`, 1080p, 3회 중앙값)

| 장면 | p50 (ms) | p99 (ms) | max (ms) | p99/p50 | Hitch (%) | Heap p99 | 신규 PSO | Vulkan 오류 | 판정 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| `pathd_d12_player` | **7.58** | 10.96 | 12.16 | 1.30 | 0.00 | 2,915 | 0 | 0 | **PASS** |
| `pathd_d12_review_cam` | **7.16** | 10.96 | 12.35 | 1.52 | 0.00 | 2,914 | 0 | 0 | **PASS** |
| `ms1_coast_player` | **5.70** | 7.94 | 9.24 | 1.26 | 0.00 | 1,997 | 0 | 0 | **PASS** |
| `ms1_canyon_player` | **1.97** | 3.61 | 5.30 | 1.73 | 0.00 | 1,783 | 0 | 0 | **PASS** |
| `ms1_meadow_player` | **2.59** | 3.90 | 4.36 | 1.50 | 0.00 | 1,800 | 0 | 0 | **PASS** |

- 기본 꺼짐 0픽셀 검증:
  - `yr_editor_overlay_tests` (`EditorOverlay: off by default has zero GPU cost and 0 pixel difference`): `RGBA8` **0픽셀 차이(바이트 동일)**, 파이프라인 생성 `0`, Vulkan 검증 오류 `0`.
  - `yunreal_player --headless` 1280×720 (`arena`, `skyline42_d1d`): 반복 실행 PNG 바이트 100% 일치(`same_bytes=True`), `validation_errors=0`.

## 4. 시각 검증 캡처

| 캡처 | 설명 |
| :--- | :--- |
| ![Transform Gizmo + imGuIZMO.quat + Sparse Prefabs](shots/g2a_02_gizmo_quat_prefab.jpg) | 오버레이 ON: 3D 변환 기즈모(RGB 화살표), `imGuIZMO.quat v4.0` 3D 쿼터니언 위젯, 희소 프리팹 아웃라이너(`beacon_left [2 ov]`, `beacon_right [1 ov]`), 병합된 Undo/Redo 이력(`x4`) |
| ![Debug Lines Hardware Depth ON](shots/g2a_03_debug_lines_depth_on.jpg) | 디버그 라인 배처(Jolt 물리 + Recast NavMesh + 광원 + 선택 바운즈) **하드웨어 Reversed-Z 깊이 테스트 ON** (`Depth: 6583 | Overlay: 15 | HW-Z`) — 벽·소품 뒤 선분이 정확히 가려짐 |
| ![Debug Lines X-Ray OFF](shots/g2a_04_debug_lines_xray_off.jpg) | 동일 프레임 **깊이 테스트 OFF (X-Ray)** (`Depth: 0 | Overlay: 6598 | X-Ray`) — 벽·바닥 너머 콜라이더와 광원 링이 투시 표시됨 |
| ![Bounds Gizmo + F3-A Subsystem Inspector](shots/g2a_05_f3a_inspector_bounds_gizmo.jpg) | 6면(`±X/±Y/±Z`) **바운즈 기즈모** + **F3-A 서브시스템 인스펙터** 플러그인 패널(8종 서브시스템, 스냅샷 `0.180 ms`) |

## 5. 실행 및 조작 방법

```powershell
. .\scripts\vulkan_env.ps1
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/03_vertical_slice/scenes/arena.yun.scene.json --edit-overlay
```
(또는 `--edit-overlay` 없이 실행한 뒤 게임 중 **`F1`** 키로 언제든 오버레이를 켜고 끌 수 있다.)

| 단축키·조작 | 동작 |
| :--- | :--- |
| `F1` | 인게임 편집·디버그 오버레이 켜기/끄기 (끄면 0비용 복귀) |
| 뷰포트 좌클릭 | 3D 엔티티 레이 피킹 선택 |
| `W` / `E` / `R` / `B` | 기즈모 모드 전환 — 이동(Translate) / 회전(Rotate) / 스케일(Scale) / 바운즈(Bounds 6면) |
| `Ctrl` 홀드 | 기즈모 드래그 스냅(이동 0.25 m, 회전 15°, 스케일 0.1) |
| `G` | 디버그 라인 하드웨어 깊이 테스트(HW-Z) ↔ X-Ray 즉시 토글 |
| `Ctrl+Z` / `Ctrl+Y` (`Ctrl+Shift+Z`) | Undo / Redo (드래그 전체 1단계 병합) |
| 상단 바 체크박스 | `Scene & Sparse Prefabs`, `Transform & Gizmo`, `Debug Lines`, `Undo / Redo History`, `F3-A Subsystem Inspector` 패널 개별 토글 |
