# Phase G2-a 한계 및 미달 기록 (`IMPOSSIBLE.md`)

Phase G2-a 구현·검증 과정에서 확인한 라이선스 차이, 구조적 한계, 의도적 절충 사항을 정량 근거와 함께 기록한다.

## 1. 서드파티 라이선스 차이: `BrutPitt/imGuIZMO.quat v4.0`

- 작업 요청에는 `imGuIZMO.quat v4.0 (MIT)`로 기재되어 있었으나, 업스트림 저장소(`https://github.com/BrutPitt/imGuIZMO.quat`, 태그 `v4.0`, 커밋 `f0328f07`)의 실제 `license.txt`를 확인한 결과 **BSD 2-Clause License** (`Copyright (c) 2018-2024 Michele Morrone`)이다.
- BSD 2-Clause는 프로젝트 허용 라이선스(MIT/BSD/Apache-2.0/zlib)에 해당하므로 채택했고 `THIRD_PARTY_LICENSES.md`에 전문을 고지했다. `ocornut/imgui`는 최신 `v1.93.1-docking`(MIT)으로 일치한다.

## 2. 인게임 오버레이 폰트(ASCII 기본 폰트) 및 다국어 표시

- `EditorOverlay`는 기존 게임 HUD(`PlayerHudOverlay`)와 충돌을 피하기 위해 독립된 ImGui 컨텍스트를 사용하며, 지연 초기화 비용을 줄이기 위해 Dear ImGui 내장 기본 폰트(ASCII)만 업로드한다.
- 따라서 오버레이 UI 패널 안에서는 한글 엔티티 이름이나 한국어 문자열이 `?`로 대체된다. `PlayerHudOverlay`와 `yunreal_editor`의 FreeType 한글/이모지 아틀라스 경로는 그대로 유지(`yr_editor_tests` 2,732 assertions 통과)되므로, 추후 한글 오버레이 표시가 필요하면 `OverlayImGuiRhi`에 동적 FreeType 폰트 로딩을 추가할 수 있다.

## 3. 3D 변환 기즈모 조작 범위

- `GizmoController`는 3D 뷰포트에서 단일 축 이동(`X`/`Y`/`Z`), 단일 축 회전, 단일 축 스케일, 6면(`±X`/`±Y`/`±Z`) 바운즈 리사이즈 드래그와 `imGuIZMO.quat v4.0` 3축 쿼터니언 트랙볼·광원 방향 위젯을 제공한다.
- 화면 평면 자유 이동 핸들(XY/YZ/XZ 평면 사각형) 및 회전 링 원주 각도 직접 투영(현재는 축 방향 화면 픽셀 델타 `0.45 deg/px` 사용)은 아직 미구현이다. 정밀 3축 회전은 패널 내 `imGuIZMO.quat v4.0` 위젯과 숫자 입력 필드로 보완한다.

## 4. 희소 프리팹 JSON Pointer 직렬화 비용

- `PrefabRegistry::resolve_instance()`와 `sync_instance_to_world()`는 모든 55종 ECS 컴포넌트를 중복 코드 없이 다루고 `schemas/yun.prefab.sparse.schema.json`·MCP JSON 왕복과 100% 일치시키기 위해 Glaze `generic_json` + `ecs::SceneComponents` JSON 직렬화를 거친다.
- 편집·스폰·원본 수정 전파 빈도(초당 수 회 이하)에서는 수백 µs~수 ms 수준으로 충분하지만, 수만 개 인스턴스를 매 프레임 실시간 전파하는 용도로는 적합하지 않다(실시간 대량 갱신은 ECS 컴포넌트 직접 순회 대상).

## 5. 헤드리스 `yunreal_player --mcp`에서의 오버레이 제어 범위

- 희소 프리팹(`prefab.*` 5종)과 Undo/Redo(`edit.*` 4종)는 `EngineRuntime` MCP 서버에 완전히 노출되어 헤드리스·창 모드 양쪽에서 AI/MCP가 호출할 수 있다.
- 반면 `EditorOverlay` 그래픽 오버레이 자체는 `yr_editor_overlay`(Layer 4)가 `yunreal_player` 창 모드(`F1` / `--edit-overlay`)와 C++ GPU 테스트에서 직접 구동하며, 별도의 `overlay.toggle` MCP RPC는 추가하지 않았다(기본 꺼짐 0비용과 `yr_runtime`의 ImGui 비의존성을 유지하기 위함).

## 6. 창 모드 플레이어에서의 입력 공유 제약

- `yunreal_player --edit-overlay`(또는 `F1`)가 켜진 동안 마우스 잠금(`relative_mouse_mode`)은 해제되어 오버레이 UI와 기즈모를 조작할 수 있지만, `--play` 스크립트나 기존 `InputPump`가 폴링하는 키보드 입력 중 ImGui가 소비하지 않는 키는 여전히 게임플레이 쪽으로 전달될 수 있다. 편집 중 게임 진행을 멈추려면 일시정지(`Esc` 또는 F3-A 인스펙터/스크립트 `time_scale=0`)를 병행해야 한다.
