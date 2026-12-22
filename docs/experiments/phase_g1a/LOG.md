# Phase G1-a(항목 234) 로그 — 범용 입력 매핑·Luau 게임플레이 스크립팅·Skyline 42 직접 플레이

- 장비: RTX 3070 Laptop, `windows-msvc-debug`(시험)·`windows-msvc-release`(측정·캡처).
- 캡처: `%LOCALAPPDATA%\YunReal\phase_g1_shots\g1a_*.png`(0 시작, 1 현관 스캔, 2 재구성, 3 타임라인 되감기, 4 대화 메뉴, 5 결말, 6 키보드 리바인딩).
- 미달·한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).

## 1. 구현

| 위치 | 내용 |
| :--- | :--- |
| `engine/platform` | 기존 `InputActionSystem`(SDL3 게임패드·방사형 데드존·JSON 리바인딩)에 우선순위 컨텍스트 스택(UI 30 > 컷신 20 > 탑승 10 > 이동 0), 탭·홀드·더블탭·코드 트리거, swizzle(`>y`)·감도 커브·배율 추가. `VirtualGamepad`(SDL 가상 게임패드, QA용) |
| `engine/script` | `LuauSystem`: Luau 0.751(MIT) 샌드박스, 스텝당 1회 SoA 버퍼 배치, `state` JSON 왕복 핫스왑, 메모리 32 MB·호출당 50 ms 한도 |
| `apps/yunreal_player` | `--play`, `--input-bindings`, `--virtual-pad`. `--play`가 없으면 새 코드는 실행되지 않음 |
| `samples/skyline42/scripts` | `play.luau`(이동·스캔·타임라인·추리/대화 메뉴·결말), `walkthrough.pad.txt`(전체 사건 자동 진행) |

## 2. 조작표

| 동작 | 키보드 | 게임패드 |
| :--- | :--- | :--- |
| 이동 / 달리기 | W A S D / Shift | 왼쪽 스틱 / R2·L3 |
| 스캔 | Q | X |
| 추리·대화 메뉴 | E | A |
| 메뉴 이동 / 확인 / 닫기 | W·S·↑·↓ / E·Enter / Tab | 십자 키·스틱 / A / B |
| 타임라인 켜기·끄기 / 되감기 | T / ← → | Y / LB·RB |
| 다시 시작(1초 길게) | Backspace | Back |
| 종료 | Esc | — |

실행(저장소 루트, 릴리스 빌드 뒤):

```powershell
. .\scripts\vulkan_env.ps1
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples/skyline42/skyline42_d1d.yun.scene.json --play samples/skyline42/scripts/play.luau
```

## 3. 검증

| 항목 | 결과 |
| :--- | :--- |
| 게임패드 | 실제 패드 없음. **SDL 가상 게임패드**로 SDL 이벤트 → 액션 → Luau → 엔진 경로를 통과해 사건 전체를 `end_surrender`까지 진행 |
| 키보드 | `--bg-input` 주입 키(W·A 이동, `--input-bindings`로 `F`에 다시 지정한 스캔)로 현관 단서 발견. 실제 키보드로 사람이 플레이하지는 않음 |
| 정지 오차 | 스틱을 놓은 뒤 1.5 s 동안 추가 이동 2~3 cm(수정 전 약 1.2 m: 빈 Luau 테이블이 JSON 객체가 되어 `character.drive`가 거부됨) |
| 끈 상태 픽셀(1080p `lit`, 48 프레임, 기준 `803927c`) | Skyline 42 D1-d·D1-a 0픽셀. arena는 21~54픽셀(채널 차 최대 1)이며 기준 빌드끼리도 8~49픽셀 |
| perf_gate `pathd_ms1` D12 2개 시점, 3회 | **PASS**. p50 13.29 / 13.32 ms, p99 15.13 / 14.36 ms(G1-b·G1-c rebase 뒤)([`results/perf_gate_d12.txt`](results/perf_gate_d12.txt)). 경로 D 에셋은 다시 만들어 쟀고 지움 |
| 플레이 중 프레임(1280×720, 5,522프레임) | p50 10.7 ms, p99 14.3 ms. 스크립트를 포함한 시뮬레이션 p50 0.31 ms, p99 0.78 ms |
| 검증 레이어 | 캡처 실행 오류 0(레이어 로드 확인). 플레이 실행에서 VUID·Validation Error 0줄, 정점 속성 미사용 경고 5줄 |
| Luau 배치(10,000 엔티티, 1회 호출) | 릴리스 2.4~4.6 ms, 디버그 20 ms |
| 디버그 전체 시험(G1-b·G1-c rebase 뒤) | **1,034/1,034 통과**(1~850, 851~1034 두 구간), `/W4 /WX` 경고 0 |
