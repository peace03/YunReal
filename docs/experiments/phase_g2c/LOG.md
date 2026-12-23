# Phase G2-c 로그 — 공간 트리거와 트랙 컷신 시퀀서 (항목 239)

- 장비: RTX 3070 Laptop 8 GB, `windows-msvc-release`(측정·캡처)·`windows-msvc-debug`(시험), Vulkan SDK 1.4.363.1 검증 레이어 켬.
- 기준: `50be8e4`(G1.5). 캡처 원본: `%LOCALAPPDATA%\YunReal\phase_g2_shots\g2c_*.png`(오너 승인 전 삭제 금지).
- 미달·한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md)

## 1. 실행과 조작

게임 안에서 보기: 테라스로 걸어 나가면 트리거가 컷신을 시작한다.

```powershell
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/skyline42/skyline42_g2c.yun.scene.json --play samples/skyline42/scripts/play.luau
```

이동은 WASD/왼쪽 스틱, 건너뛰기는 **Space 또는 패드 B를 0.6초 길게**.

연출 도구로 열기: 멈춘 상태로 열린다. `samples/skyline42/sequences/terrace_standoff.yun.seq.json`을 고쳐 저장하면 시각을 유지한 채 바로 반영된다.

```powershell
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/skyline42/skyline42_d1d.yun.scene.json --play samples/skyline42/scripts/director.luau
```

| 동작 | 키보드 | 게임패드 |
| :--- | :--- | :--- |
| 재생 / 멈춤 | Space | A |
| 스크럽(느리게) | ← → (Shift) | LB·RB (R2) |
| 처음 / 끝 | Home / End | 십자 ← / → |
| 건너뛰기 | Backspace | Y |
| 다시 열기 | Enter | Start |

자동 시연: 위 명령에 `--virtual-pad samples/skyline42/scripts/g2c_skip.pad.txt`(첫 명령) 또는 `g2c_scrub.pad.txt`(둘째)를 더한다. `%OUT%`는 캡처 폴더로 바꿔 쓴다.

## 2. 구현

| 위치 | 내용 |
| :--- | :--- |
| `engine/sequencer` (`yr_sequencer`, Layer 2, 새 모듈) | `TriggerWorld`(겹침 차이 → Enter/Stay/Exit), `evaluate(sequence, t)`(시간만의 순수 함수)와 상태 해시, `SequencePlayer`(재생·탐색·건너뛰기) |
| `engine/ecs` | `TriggerVolume`, `TriggerActor` |
| `engine/runtime/src/runtime_sequencer*.cpp`, `runtime_triggers.cpp` | 카메라·위치·조명·포즈·얼굴·음성 적용과 복원, 이벤트 코루틴, MCP `sequence.*`·`trigger.*` |
| `engine/audio` | 파일 음성의 시작 위치·현재 위치·실행 중 음량 |
| `engine/animation` | 클립의 임의 시각 포즈와 두 포즈 섞기 |
| `apps/yunreal_player/src/player_sequence.*` | 건너뛰기 입력, 자막, 게임 HUD 숨김, 원시 입력 차단 |
| `samples/skyline42` | 트리거 장면, 모든 트랙을 쓰는 10초 컷신, 음성과 립싱크, `director.luau` |

규칙은 `docs/architecture/03-ecs-and-scene-schema.md`, 도구는 `05-ai-bridge-and-mcp.md` 12절, 형식은 `schemas/yun.sequence.schema.json`.

### 결정

- **건너뛰기와 중단은 다르다.** 건너뛰기는 필수 이벤트의 남은 단계를 기다림 없이 실행하고 `keep` 트랙을 마지막 키에 놓는다. 중단(`stop`)은 아무것도 실행하지 않고 전부 되돌린다.
- **탐색은 이벤트를 부르지 않는다.** 스크럽할 때마다 문이 열리거나 사건이 진행되면 되돌릴 수 없기 때문이다.
- **이벤트가 부를 수 있는 도구는 허용 목록 14개뿐이다.** 생성된 파일이 파일 쓰기나 장면 로드를 부르지 못한다.
- **멈춘 컷신은 시뮬레이션도 멈춘다.** 물리·이동이 진행되면 같은 시각이 같은 화면이 되지 않는다.
- **카메라 디렉터는 계속 돌고 컷신 카메라가 그 뒤에 덮어쓴다.** 그래서 끝날 때 살아 있는 게임 카메라로 바로 이어진다.

## 3. 검증

| 항목 | 결과 |
| :--- | :--- |
| 결정적 탐색(단위) | 앞으로 재생·되감기·무작위 점프로 같은 시각에 닿으면 상태 해시가 같다. `yr_sequencer_tests` 19건, 22,318개 단언 |
| 결정적 탐색(GPU, Skyline 42 1280×720 헤드리스) | 4 s로 바로 간 화면과 9 → 1 → 8 → 4 s로 뛴 화면이 **0픽셀** 차이. 서로 다른 시각을 먼저 렌더한 뒤 4 s(8 s·1 s에서) 또는 7.5 s(9.5 s·1 s에서, SN-4 얼굴)로 뛰어도 서로 **0픽셀** |
| 결정적 탐색(런타임) | 카메라·위치·조명·포즈 값이 경로와 무관하게 같다(`[239]`) |
| 결정적 탐색(플레이어 창) | 4.67 s를 스크럽 전진과 되감기로 닿아 상태 해시가 같다(`d44e46bb6bc1ef52`). 창 캡처는 아래 참고 |
| 건너뛰기 | 컷신 3 s 무렵 B 길게 → 경관이 자리를 옮기고(필수), 스캔 연출(선택)은 실행되지 않음. 이후 바로 이동 가능 |
| 입력 차단 | 컷신 중 이동·시점 스틱을 1초 밀어도 SN4 위치(3.500, -4.600)와 게임 시점 상태(`free_look=false`)가 그대로 |
| 끈 상태 픽셀(1080p `lit`, 48프레임, 기준 `50be8e4`) | skyline42_d1d·upsilon_v2·elevator_deck_a **0픽셀**(PNG 바이트 동일) |
| perf_gate 경로 D 3회 | **PASS**. 최종 바이너리 p50 **13.60 / 13.30 ms**, p99 17.51 / 15.58 ms. 컷 잔상 수정 전 바이너리는 13.36 / 13.37 ms, 바로 이어 잰 변경 전(`50be8e4`)은 13.32 / 13.32 ms, p99 16.21 / 17.08 ms. 차이는 실행 간 변동 안이다([`results/perf_gate.txt`](results/perf_gate.txt)) |
| 컷신 갱신 비용(릴리스 CPU) | 스텝당 0.19 ms(5 s 시점). 최대 3.4~4.5 ms는 음성 파일을 여는 스텝 |
| Vulkan 검증 오류 | 픽셀 비교·perf_gate·패드 시연 모두 0. 기준에도 있던 정점 속성 미사용 경고는 남아 있음 |
| 디버그 전체 시험 | **1,068/1,068 통과**(알려진 예외인 지형 G-Buffer 2.0 ms 시험 포함), 4개 병렬, 엔진 코드 `/W4 /WX` 경고 0 |

Skyline 42 창 캡처를 두 경로로 비교하면 82만 픽셀이 다르고, 그중 차이가 4를 넘는 것은 2,174픽셀이다. 그러나 **아무것도 움직이지 않고 멈춘 채** 연속으로 세 번 찍어도 24만~94만 픽셀(4 초과 1,835~1,988)이 다르다. TAA의 프레임별 지터가 만드는 차이와 같은 크기이고, 시퀀스 상태는 같다.

## 4. 도중에 찾아 고친 것

- **상대 경로 `--scene`에서 도구 경로 거절**: `f2a_tool_path`가 상대 장면 폴더를 절대 허용 루트와 비교해 `facial.*`까지 "허용 루트 밖"으로 거절했다. 비교 전에 절대 경로로 바꾼다.
- **재생 시각 밀림**: 스텝마다 반올림해 10초에 어긋남이 쌓였다. 누적 시계는 원래 값으로 두고 읽을 때만 1 µs로 맞춘다.
- **컷 직후 잔상**: 컷신 카메라가 샷을 바꿔도 TAA·노출 이력이 이전 샷에서 이어졌다. 샷이 바뀌거나 시각이 0.25 s 넘게 뛰면 이력을 비운다. 크로스페이드 중에는 비우지 않는다.
- **자막이 화면 밖에 놓임**: HUD 루트 패널은 내용 크기로 줄어들어 아래쪽 기준이 되지 못했다. 아래 가운데에 고정한 스택으로 바꿨다.

## 5. 라이선스

새 서드파티 없음. 음성 `sn4_hold_the_light.wav`는 엔진 `audio.tts`(Kokoro-82M, Apache-2.0)로 만든 합성 음성이고 립싱크는 `facial.bake_lipsync` 결과다.
