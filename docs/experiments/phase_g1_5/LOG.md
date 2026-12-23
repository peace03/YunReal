# Phase G1.5 로그 — 타이틀부터 엔딩까지 한 번에 도는 Skyline 42

- 장비: RTX 3070 Laptop 8 GB, `windows-msvc-release`(측정·캡처)·`windows-msvc-debug`(시험), Vulkan SDK 1.4.363.1 검증 레이어 켬.
- 기준: `01830bc`. 캡처 원본: `%LOCALAPPDATA%\YunReal\phase_g1b_shots\g15_*.png`(오너 승인 전 삭제 금지).
- 미달·한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md)

## 1. 실행과 조작

```powershell
. .\scripts\vulkan_env.ps1
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/skyline42/skyline42_d1d.yun.scene.json --play samples/skyline42/scripts/play.luau --frontend-ui
```

| 동작 | 키보드·마우스 | 게임패드 |
| :--- | :--- | :--- |
| 이동 / 달리기 | W A S D / Shift | 왼쪽 스틱 / R2·L3 |
| 시점 회전 / 자동 시점으로 복귀 | 마우스 / C·가운데 버튼 | 오른쪽 스틱 / R3 |
| 스캔 | Q | X |
| 추리·대화 메뉴 | E | A |
| 메뉴 이동 / 확인 / 닫기 | W·S·↑·↓ / E·Enter / Tab | 십자 키·왼쪽 스틱 / A / B |
| 타임라인 켜기·끄기 / 되감기 | T / ← → | Y / LB·RB |
| 사건 다시 시작(1초 길게) | Backspace | Back |
| 일시정지 | Esc | Start |
| 타이틀·일시정지·설정 화면 | 방향키·WASD, Enter·Space, Esc·Backspace, 마우스 클릭 | 십자 키·왼쪽 스틱, A, B |

자동 완주(QA·데모): 위 명령에 `--virtual-pad samples/skyline42/scripts/full_loop.pad.txt`를 더한다(`%OUT%`는 캡처 폴더로 바꿔 쓴다).

## 2. 구현

| 위치 | 내용 |
| :--- | :--- |
| `apps/yunreal_player/src/player_flow.*` | `FlowSession`: 화면 스택과 플레이 스크립트를 잇는다. 새 게임·불러오기는 G1-c `begin_scene_transition`을 실제 로더로 쓴다 |
| `apps/yunreal_player/src/player_pad_driver.*` | QA 드라이버가 메뉴·로딩·포커스 이탈까지 조작. `log`는 화면·컨텍스트 층·오디오 스냅샷을 함께 남긴다 |
| `engine/flow` | 호스트 훅(`begin_session`·`session_started`·`session_ended`·`capture_play_state`), 스크립트가 띄우는 엔딩(`finish_game`)·자막. 저장 슬롯에 스크립트 `state` 추가. 설정에 마우스·스틱 감도, 상하 반전 추가 |
| `engine/platform` | 컨텍스트 스택 전체의 저장·복원(`layers`·`restore_contexts`), 포커스 획득 이벤트 |
| `engine/narrative` | 카메라 디렉터의 플레이어 시점(`director_look`·`director_recenter`). explore·scan 궤도에만 더하므로 스프링 암 구 투사가 그대로 벽을 막는다 |
| `engine/runtime` | MCP `camera.look`, 그래픽 프리셋의 실시간 적용, 저장된 장면으로 전환(`TransitionDesc::scene_json`), 포렌식 워밍업 |
| `engine/script` | `LuauSystem::restore_state` → 스크립트 `restored(state, yr)` |
| `engine/ui` | 글리프를 작업 스레드에서 미리 굽는 `MsdfUiFont::prebake` |

## 3. 첫 스캔 멈춤

원인은 셰이더 파이프라인이 아니었다. 단서 이름표용 MSDF 글꼴 아틀라스를 첫 스캔 프레임에서 CPU로 구웠고, 이것이 약 1.8 s였다. 같은 프레임에서 만들던 파이프라인 6개는 17~39 ms뿐이다.
글꼴은 로딩 중 작업 스레드에서 굽고, 파이프라인은 prewarm(처음 실행)과 전환 가림막 뒤(새 게임·불러오기)에서 만든다.

| 1280×720, 같은 패드 입력 | 수정 전(3회) | 수정 후(2회) |
| :--- | ---: | ---: |
| 첫 스캔 부근 최장 프레임 | 2,536.8 / 1,831.2 / 1,791.7 ms | 21.9 / 21.1 ms |
| 그 프레임에서 만든 파이프라인 | 6 | 0 |
| p50 | 10.97 / 10.35 / 10.14 ms | 10.84 / 10.30 ms |
| p99 | 21.8 / 15.2 / 14.5 ms | 15.8 / 13.5 ms |

전체 루프(타이틀부터, 캡처 없음, 8,276프레임)에서는 p50 10.71, p99 14.67 ms이고 플레이 중 최장 프레임은 25.7 ms다. 더 긴 프레임은 모두 메뉴나 가림막 뒤다: 장면 교체 223·214 ms, 해상도 변경 223 ms, 저장 47 ms.

같은 방법으로 찾은 두 번째 멈춤도 없앴다. 새 자막이 처음 나올 때 한글 글리프를 그 자리에서 구워 75~214 ms 프레임이 8회 있었다. 문구 표의 글자를 미리 구워 두자 사라졌다.

## 4. 화면 전환 때 입력·오디오 복원

한 번의 자동 완주에서 남긴 로그다(타임라인을 연 채 포커스를 잃었다가 되찾음).

| 시점 | 오디오 스냅샷 | 컨텍스트 층(위 → 아래) |
| :--- | :--- | :--- |
| 타임라인 열림 | gameplay(1.00) | `flow_system, timeline, movement` |
| 포커스 잃음 | focus_lost(0.00, 음소거) | `ui_focus_lost, flow_system, timeline, movement` |
| 포커스 되찾음 | gameplay(1.00) | `flow_system, timeline, movement` |
| 일시정지 | pause(0.65, 로패스 1,800 Hz) | `ui_pause, flow_system, movement` |
| 설정 적용 뒤 일시정지로 복귀 | pause(0.65, 로패스 1,800 Hz) | `ui_pause, flow_system, movement` |
| 저장 화면 | menu(0.90) | `ui_saveload, ui_pause, flow_system, movement` |
| 불러온 게임 | gameplay(1.00) | `flow_system, movement` |
| 엔딩 → 타이틀 | ending(0.95) → menu(0.90) | `ui_ending` → `ui_title` |

전환 실패를 주입해도 양쪽 모두 바뀌지 않는 것과, 메뉴 뒤에서 움직인 마우스가 닫은 뒤 시점에 튀지 않는 것은 `tests/unit/flow/test_flow.cpp`의 `[g1_5]`가 확인한다.

시점 입력 차단: 스크립트 메뉴(`ui`)·컷신(`cutscene`)·타임라인(`timeline`) 층은 아래 층 입력을 막고, `camera.look`은 대화·컷신 샷과 스크럽 중 `accepted=false`로 버린다. 완주 로그에서 엔딩 컷신 중 마우스를 400 px 움직여도 카메라 위치·각도가 같았다.

## 5. 검증

| 항목 | 결과 |
| :--- | :--- |
| 한 번에 도는 완주 | 타이틀 → 새 게임 → 시점 회전 → 첫 스캔 → 일시정지 → 설정 → 저장 → 타이틀 → 불러오기 → `end_surrender` → 엔딩 → 타이틀 → 종료. 가상 패드, 종료 코드 0, 건너뛴 명령 0 |
| 저장·불러오기 | 위치·카메라·밝혀낸 사실 8개·스크립트 상태 복원. 슬롯 델타 약 1.5 KB |
| 기존 `walkthrough.pad.txt`(`--play`만) | 끝까지 진행, 종료 코드 0 |
| 끈 상태 픽셀(1080p `lit`, 48프레임, 기준 `01830bc`) | skyline42_d1d·upsilon_v2·elevator_deck_a **0픽셀**(PNG 바이트 동일). 경로 D12는 0픽셀이 아니다: 새 빌드와 기준의 차이가 0~75픽셀(채널 차 1)이다. 기준 빌드끼리도 2~42픽셀 다르고, 반복 4회 중 2회는 기준 1회와 픽셀이 모두 같아 GPU 비결정성으로 본다 |
| perf_gate `pathd_ms1` 3회 | **5/5 PASS**. 경로 D p50 **13.22 / 13.29 ms**, p99 14.34 / 14.25 ms, 정상 상태 새 파이프라인 0([`results/perf_gate.txt`](results/perf_gate.txt)) |
| Vulkan 검증 오류 | 완주·헤드리스 캡처·perf_gate 모두 0. 기준 빌드에도 있던 정점 속성 미사용 경고는 남아 있음 |
| 디버그 전체 시험 | **1,041/1,041 통과**(제외 대상이던 지형 G-Buffer 2.0 ms 시험 포함), 엔진 코드 `/W4 /WX` 경고 0 |

전체 시험·perf_gate·픽셀 비교 뒤에 바꾼 것은 `--play` HUD 좌표를 창 높이에 맞추는 플레이어 코드 하나다. 그 뒤 양쪽 구성을 다시 빌드하고 완주를 다시 돌렸다.

## 6. 도중에 찾아 고친 것

- **MCP 응답 오염**: 엔진 여러 곳이 쓰는 `spdlog::warn`·`info`가 stdout으로 나가 `--mcp`의 JSON-RPC 줄을 깨뜨렸다. 새 로그 한 줄이 전환 응답을 깨면서 드러났다. `init_logging`이 기본 로거도 stderr로 돌린다.
- **설정이 저장되지 않는 배치**: 설정 화면에서 아래로만 내려가면 '적용'이 아니라 '취소'에 닿았다. 저장 화면은 '저장' 대신 '불러오기'에 닿아 진행을 잃을 수 있었다. 두 화면의 버튼 순서를 바꿨다.
- **저장한 단서가 돌아오지 않음**: 같은 서사 그래프를 쓰는 장면으로 바꾸면 이전 진행도가 남았다. 레벨을 바꿀 때 서사 상태를 비우고 저장된 `fired` 목록을 다시 재생한다.
- **해상도를 바꾸면 HUD가 어긋남**: `yr.hud` 좌표가 720p 픽셀 그대로라 1600×900에서 아래 문구가 떠올랐다. 창 높이에 맞춰 키운다.
