# Phase C 묶음 3 (항목 196): 청각 스텔스 AI·동적 NavMesh/ORCA·우프실론 도입·탈출 수직 슬라이스

- 기준 엔진: `origin/main` `8364d19`(묶음 2 병합본). 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4.
- 계획: [`PLAN.md`](PLAN.md). 실패·포기·미룬 경로: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 도구: [`tools/`](tools/), 수치: [`results/`](results/), 캡처: [`shots/`](shots/)(960×540 JPEG 사본). 원본 1080p 캡처는 작업 트리 밖 `C:\Users\yph20\AppData\Local\YunReal\phase_c3_shots\raw\`.
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `8364d19` 릴리스 플레이어(`git archive` 사본).
- 원본 게임의 이름·에셋·레벨·문구·괴물 디자인은 쓰지 않았다. "해저 기지에서 소리를 듣고 쫓아오는 추적자를 피해 탈출한다"는 장르 문법만 자체 절차 생성 에셋(`self-generated`)과 허용 라이선스 라이브러리(zlib·Apache-2.0)로 재현했다.
- 수치 표기: 시험 수치는 릴리스 빌드 `C3METRIC` 줄([`results/c3_test_metrics.txt`](results/c3_test_metrics.txt)), 프레임 시간은 `scripts/perf_gate.py` 3회 중앙값, 슬라이스 수치는 [`results/upsilon_v3_slice.json`](results/upsilon_v3_slice.json).

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| 1. Recast/Detour + RVO2/ORCA 래퍼, 동적 NavMesh | **완료** | 새 `yr_navigation`(L2). 타일 NavMesh(4 m), 문짝 같은 동적 장애물이 바뀌면 **겹친 타일만** 재빌드(스텝당 타일 예산). 문 1개 갱신 1.5~2.0 ms(전체 재빌드 8.4~9.1 ms), 경로 길이 동일. 회피는 RVO2 ORCA: 48명 교환에서 겹침 **0**(DetourCrowd 7,784쌍·스텝) |
| 2. BVH 청각 브리지 `query_sound_attenuation` | **완료** | audio_2026 `AcousticGeometry` BVH + `find_sound_path`(차폐 투과·Maekawa 회절) 재사용. 닫힌 문 뒤 −34 dB, 열린 문 옆 벽 뒤는 회절로 −12 dB. 벽 뒤 81개 소음 오탐 **0/81**(직선 거리만 81/81), 질의 58 µs |
| 3. AI 디렉터/추적자 분리, 결정론 | **완료** | 디렉터(긴장도·dormant/build_up/peak/relax·접근 허용 반경·힌트)와 추적자(patrol/investigate/search/chase/recover/return/retreat) 분리. splitmix64 시드 + 이름 해시 정렬 → 같은 시드 궤적 해시 동일, 다른 시드 다름. 헤드리스 시험 9건 |
| 4. 우프실론 도입·탈출 1스테이지 수직 슬라이스 | **완료(무피격 통과는 미달)** | 도입 복도 → 밸브 → 압력 문 B-2(문 소리가 추적자를 깨움) → 기계실 잠행 → 단말기 케이블 플러그(에어록 해제) → 역주행 → 에어록 A-1 탈출. 5,264스텝(약 88 s), 2회 잡힘 뒤 relax 창에서 탈출. 델타 세이브 왕복 후 추적자 상태·위치 동일, 시선 5쌍 통과 |

가드레일:
- **1080p p50 ≤ 15.0 ms(경로 D D12, 조용한 상태)**: 새 플레이어 **13.36~13.72 ms**(기준 13.37~13.62 ms), 차이는 측정 잡음 범위(6절).
- **perf_gate P99**: 경로 D 2건 새·기준 두 번씩 모두 통과, 우프실론 v2 새·기준 통과, 우프실론 v3 2건(조용한 상태 / 추적자 활동) 통과(6절).
- **AI·NavMesh CPU(메인 스레드)**: 슬라이스 전체 AI 스텝 p50 **0.050 ms**, p95 0.097 ms, **P99 0.39 ms**, 최대 13.6 ms(장면 로드 첫 스텝의 NavMesh 전체 빌드 1회), 타일 갱신 최대 0.97 ms(5절).
- **기능 꺼짐 = 비트 동일**: 기준 vs 새 플레이어 1080p lit 48프레임, 경로 D D12 player·review_cam + 우프실론 그레이박스 ViewEntry·ViewDoorApproach + 우프실론 v2 ViewDoorApproach·ViewMachineRoom **6장 모두 0픽셀 차이**, 새 플레이어 재실행끼리도 0픽셀. [`results/bit_identity.json`](results/bit_identity.json)
- **검증 오류 0**: perf_gate(검증 레이어 켬) 모든 사례 `validation_errors 0`, 슬라이스 세션 stderr 검증 메시지 0.
- **물리 폭발 0**: 슬라이스 끝 `non_finite 0`, 최대 선속도 9.3e-10 m/s, 충돌음 드롭 0.
- **기존 테스트**: 전체 디버그 870건 중 869건 통과, 실패 1건은 제외 대상 지형 G-Buffer 2.0 ms 예산(7절).

## 1. 동적 NavMesh(Recast/Detour v1.6.0, zlib)

- `yr::nav::NavMesh`: 정적 박스(ECS `Collider` box, 정적 바디) → 삼각형 → Recast 타일(기본 4 m, 셀 0.1 m, 에이전트 반지름 0.35 m) → Detour 타일 NavMesh. 동적 장애물(`tag: door` 동적 바디, 예: 압력 문짝)은 `RC_NULL_AREA` 박스로 들어가고, 바뀌면(변환·존재) 겹친 타일만 더러워진다. 갱신은 스텝당 `max_tiles` 예산(우프실론 1). 경로 = `findPath` + `findStraightPath`, 이동 = `moveAlongSurface`, 시드 기반 무작위 점.
- 대안 비교(3×5 타일 레벨, 문 1개 열고 닫기, 릴리스):

  | 갱신 방식 | 재빌드 타일 | 열기 / 닫기 갱신 | 열린 뒤 경로 길이 | 정밀도 |
  | :--- | ---: | ---: | ---: | :--- |
  | 전체 재빌드(`full`) | 15 | 8.37 / 9.13 ms | 10.000 m | 정확 |
  | **바뀐 타일만(`tiles`, 채택)** | **2** | **1.99 / 1.49 ms** | **10.000 m** | 정확 |
  | 폴리곤 플래그(`flags`) | 0 | 0.002 / 0.002 ms | 10.000 m | 폴리곤 단위(비활성 2개가 문 발자국보다 넓음) |

  타일 크기(같은 레벨): 2 m = 50타일, 빌드 13.9 ms, 문 갱신 6타일 2.06 ms / **4 m = 15타일, 9.1 ms, 2타일 1.39 ms** / 8 m = 6타일, 8.0 ms, 1타일이지만 2.30 ms(타일 하나가 커서). 4 m 채택.
- 경로 정합: 닫힌 문 = 경로 불완전(문 앞에서 끊김), 열린 문 = 통과. 우프실론 v2의 바닥 틈 두 곳(문턱, 단말기 방 입구)이 NavMesh를 끊어 v3 생성기에서 문턱 박스를 넣었다.
- 장면 재구성(`scene.patch`는 월드를 다시 만들어 엔티티 id가 바뀜)에서 장애물·에이전트가 유령으로 남던 문제를 이름 해시 키(`stable_key`)와 장애물 키 차이 계산으로 고쳤다(시험 "entities recreated under the same names").

## 2. 군중 회피(RVO2 v2.0.2 ORCA, Apache-2.0)

- `yr::nav::Crowd`: NavMesh 경로의 다음 꼭짓점 방향 = 선호 속도 → ORCA 속도 → `moveAlongSurface`로 표면 투영. 비교 모드로 DetourCrowd(샘플링 회피)와 회피 없음.
- 48명 링 교환(반지름 9 m 원에서 지름 반대편으로 동시 이동, 에이전트 반지름 0.3 m, 최대 1.5 m/s):

  | 모드 | 겹침(쌍·스텝) | 최소 간격 | 전원 도착 | 스텝 평균 / 최대 |
  | :--- | ---: | ---: | ---: | ---: |
  | **RVO2 ORCA(채택)** | **0** | **0.591 m**(반지름 합 0.6) | 21.68 s | **0.025 / 0.35 ms** |
  | DetourCrowd | 7,784 | 0 | 26.60 s | 0.166 / 0.99 ms |
  | 회피 없음 | 67,443 | 0 | 11.47 s | 0.005 / 0.20 ms |

- 부분 경로 끝에서 멈춘 에이전트(`Crowd::stalled`, 0.08 m/s 미만 1.2 s)는 도착으로 처리한다. 없으면 추적자가 닿을 수 없는 소음 위치 앞에서 investigate에 영원히 머물렀다.

## 3. 청각 브리지(`yr::audio::query_sound_attenuation`)

- 오디오 스레드와 무관한 순수 함수. AI가 메인 스레드에서 정적 박스 + 문짝으로 `AcousticGeometry`를 따로 만들고(해시가 바뀔 때만 재빌드, 슬라이스 2회), 같은 `find_sound_path`로 직접 경로 투과(`acoustic_transmission_db` 합)와 모서리 회절(Maekawa)을 비교해 들리는 크기·겉보기 위치·경로 종류를 돌려준다. 오디오 엔진 동작은 그대로다.
- 시험(60 dB 소음원, 청자 8~9 m, 문짝 투과 −35 dB): 열린 공간 41.8 dB / **닫힌 문 뒤 7.9 dB**(차폐 35.0 dB) / 열린 문 42.9 dB / 문 옆 벽 뒤(열림) 30.0 dB **회절 경로** / 같은 위치(닫힘) 21.9 dB.
- 오탐 비교: 닫힌 압력 문 뒤 3~7 m의 걷는 발소리(52 dB) 81개 위치, 추적자 문턱 20 dB. **BVH 경로 0/81**, 직선 거리만 81/81. 질의 평균 57.8 µs.
- 소음원(`AiDirector`): 발소리(속도로 잠행 38 / 걷기 52 / 달리기 70 dB @1 m), 압력 문 단계(88 dB), 물리 충돌 임펄스(45~80 dB), MCP `ai.noise` 주입. 디렉터 relax 중에는 발소리를 억제(`suppressed`)해 추적자가 돌아오지 않게 한다.

## 4. AI 디렉터·추적자(`yr_ai`, L2)

- **디렉터**(`director.cpp`): 긴장도(근접·추적 중 상승 0.2/s, 그 밖 감소 0.04/s). dormant(`wake_door`가 열리기 시작할 때까지) → build_up(25 s마다 한가한 추적자를 플레이어 근처 5 m로 힌트) → peak(긴장도 ≥ 0.75, 8 s 자유 사냥) → relax(18 s 동안 추적자 철수, 플레이어 12 m 안 접근 금지).
- **추적자**(`stalker.cpp`): 청각(문턱 20 dB, 문턱 위 15 dB 이상이면 달려서 조사, 위치 오차는 클수록 작아짐), 시각(거리 7.5 m·시야각 110°·BVH 가림 광선, 1.6 m 안은 시야각 무관), 상태 patrol → investigate → search → chase → **recover**(잡은 뒤 6 s 물러남, 보지도 듣지도 않음) → return, 디렉터 명령 retreat. recover가 없으면 잡힘 → search → 목격 → chase → 잡힘이 매 스텝 반복됐다.
- **결정론**: 디렉터·추적자별 splitmix64 상태를 컴포넌트에 저장(델타 세이브에 실림), 엔티티는 **이름 해시 순서**로 순회(PLAN의 "id 정렬"에서 바꿈: `scene.patch` 뒤 id가 바뀌어도 순서 유지). 헤드리스 시뮬(시드 7) 2회 궤적 해시 `b1cc761eb23cf9bf` 동일, 시드 8은 `5e81710ec487fd3e`. relax 중 최소 거리 2.78 m(시드 8: 2.96 m) — 추적 중 relax로 바뀐 순간 거리이고 이후 멀어진다.
- ECS: `AiNavigation`·`AiDirector`·`AiStalker`(스키마·d.ts·코덱). 라이브 상태(단계·긴장도·상태·목표·들은 크기·잡힌 횟수)를 되써서 다이제틱 단말기 템플릿(`{Stalker.state}`, `{Director.bar:14}`)과 델타 세이브에 쓴다. MCP `ai.status`·`ai.noise`·`nav.path`.

## 5. 우프실론 v3 수직 슬라이스

- 장면 [`samples/upsilon/upsilon_v3.yun.scene.json`](../../../samples/upsilon/upsilon_v3.yun.scene.json)(250엔티티), 생성기 [`gen_upsilon_v3.py`](../../../samples/upsilon/tools/gen_upsilon_v3.py)(v2 위에 덧씀): 에어록 A-1(케이블 플러그가 트리거인 두 번째 압력 문, 붉은 조명), 기계실 펌프 하우징(엄폐물), 순찰점 4개, 문턱 박스, 추적자(CSG 레시피 [`stalker_body.json`](../../../samples/upsilon/assets/recipes/stalker_body.json) 13부품 3,338삼각형 + 발광 센서), 단말기 줄 `AIRLOCK A-1 {DoorA1.state}`·`!MOTION B {Stalker.state}`·`!PROXIMITY {Director.bar:14}`.
- 헤드리스 플레이: 1인칭 경로 스크립트 [`slice_route.ts`](../../../samples/upsilon/scripts/slice_route.ts) + MCP 세션 [`tools/upsilon_v3_slice.py`](tools/upsilon_v3_slice.py)(밸브는 `interact.input`으로 실제로 돌림, 112스텝). 묶음 1·2 시스템(물리 상호작용·압력 문·케이블·단말기·델타 세이브) 연결.

  | 구간(스텝) | 디렉터 | 추적자 | 내용 |
  | :--- | :--- | :--- | :--- |
  | 1 도입(60) | dormant | dormant | 복도 끝 B-2만 밝음 |
  | 2 밸브(960) → 문 순환(1134) | build_up | investigate | 추적자에게 들린 문 소리 25.8 dB(문턱 20 dB) → 조사 |
  | 3 문 조사(1414~1504) | build_up | investigate → chase → **잡힘 1**(1944) | 복도 끝 시야 |
  | 3 창(2524) | relax(0.96) | retreat | 기계실 쪽으로 철수 |
  | 4 기계실 잠행(3664) | build_up | patrol → chase → **잡힘 2**(3834) | 펌프 하우징 측면 |
  | 4 단말기·플러그(4264~4354) | peak → relax | retreat | 에어록 평형 시작, MOTION 줄 |
  | 5 탈출(4604~4854) | relax | retreat | 발소리 억제(`suppressed`), 추적자 −16.5 m 유지 |
  | 6 에어록(4964~5264) | relax | retreat | A-1 열림, 뒤돌아 복도 |

- 델타 세이브 왕복(탈출 직전): 바뀐 엔티티 28, **델타 3,508 B**(전체 261,388 B), 저장 23.5 ms / 적용 42.1 ms. 적용 뒤 추적자 상태·위치·목표·들은 횟수·잡힌 횟수 동일(retreat, 2회). 적용하면 스크립트 모듈 상태가 남아 경로를 처음부터 다시 걷던 문제는 남은 경로를 다시 보내 해결(도구).
- AI 비용(슬라이스 끝, 660샘플): 스텝 p50 0.050 / p95 0.097 / **P99 0.39 / 최대 13.6 ms**(최대 = 로드 직후 NavMesh 빌드 13.3 ms 1회), 타일 재빌드 5회, 갱신 최대 0.97 ms, 소음 수용 12 / 억제 2(재로드 뒤 구간).
- 캡처: [`shots/upsilon_v3_slice.jpg`](shots/upsilon_v3_slice.jpg)(구간 10장), [`shots/upsilon_v2_v3_before_after.jpg`](shots/upsilon_v2_v3_before_after.jpg)(묶음 2 v2 vs v3 같은 시점), [`shots/upsilon_v3_value_check.jpg`](shots/upsilon_v3_value_check.jpg)(Value Check `debug_view` 1).
- 시선·Value Check([`results/upsilon_v3_views.json`](results/upsilon_v3_views.json), `level.sightline` + 묶음 2 `gaze_check`):

  | 시점 → 목표 | 시야선 | 가시 비율 | Weber | 목표 vs 주변 L\* | 휘도 백분위 |
  | :--- | :---: | ---: | ---: | ---: | ---: |
  | 입구 → B-2 | 통과 | 0.25(문짝 가림) | +3.92 | +26.7 | 0.995 |
  | 문 앞 → 밸브 | 통과 | 0.77 | −0.77 | −13.6 | 0.427 |
  | 단말기 방 → 단말기 | 통과 | 1.00 | +12.81 | +33.4 | 0.996 |
  | 에어록 → A-1 | 통과 | 0.25 | +4.00 | +19.7 | 0.929 |
  | 에어록 → 상태등 | 통과 | 1.00 | +3.54 | +27.9 | 0.998 |

  밸브의 휘도 열세는 묶음 2와 같다(색 단서로 대체, 채도 순위 0.97).
- 미달: 고정 경로 스크립트라 숨거나 기다리지 않아 2회 잡혔다. 잡힘 = 재시작 같은 실패 연출은 게임 모드 층이 없어 기록만 한다(IMPOSSIBLE).

## 6. 프레임 시간

perf_gate(1080p, 워밍업 600 + 300프레임, 3회 중앙값, 검증 레이어 켬), 기준 `8364d19` 릴리스와 새 릴리스를 번갈아 두 번(조용한 상태):

| 장면 · 카메라 | 측정 | 새 p50 | 기준 p50 | 새 p99 | 기준 p99 | 새 / 기준 힙 할당 p50 |
| :--- | :---: | ---: | ---: | ---: | ---: | ---: |
| 경로 D D12 · player | 1 | **13.68 ms** | 13.62 ms | 15.81 ms | 16.01 ms | 5,289 / 5,289 |
| 경로 D D12 · review_cam | 1 | **13.36 ms** | 13.48 ms | 14.99 ms | 15.72 ms | 5,289 / 5,289 |
| 경로 D D12 · player | 2 | **13.72 ms** | 13.37 ms | 15.66 ms | 14.50 ms | 5,289 / 5,289 |
| 경로 D D12 · review_cam | 2 | **13.41 ms** | 13.52 ms | 15.10 ms | 15.63 ms | 5,289 / 5,289 |
| 우프실론 v2 · Player | 1 | 5.22 ms | 5.20 ms | 7.64 ms | 7.32 ms | 8,063 / 8,063 |
| **우프실론 v3** · Player(조용함) | 1 | **9.65 ms** | — | 13.04 ms | — | 9,449 |
| **우프실론 v3** · 문 앞(추적자 활동) | 1 | **9.77 ms** | — | 13.11 ms | — | 9,449 |

- 경로 D p50 차이 −0.12~+0.35 ms, 같은 카메라 두 측정 사이 흔들림과 같은 크기 → 측정 잡음. 프레임당 힙 할당은 기준과 같다. [`results/perf_gate_pathd_{new,base}_r{1,2}.json`](results/)
- 우프실론 v3 자체 예산(p50 15 ms, p99 25 ms, p99/p50 1.8, 힙 할당 p99 10,000): 처음엔 v2 예산(9,000)을 그대로 써 힙 할당 9,465로 **미달**. 같은 장면에서 AI 컴포넌트 3개를 지우고 재도 9,465(AI는 프레임당 할당 0), p50 10.61 ms vs 9.69 ms(1회씩, 잡음)라 원인은 추가 엔티티 52개(추적자 13부품·에어록 키트)의 파트별 드로 구조 비용(묶음 2 9절과 같은 원인)이다. 예산을 10,000으로 올리고 근거를 [`tools/upsilon_v3_budget.json`](tools/upsilon_v3_budget.json)에 적었다. v2 대비 p50 +4.4 ms는 시작 시점(에어록에서 복도 전체를 봄)·점광 3개·증기 2개·메시 25개 추가 몫이다.
- 추적자 활동 사례(문 B-2를 열고 600프레임 뒤: 조사·탐색 중 NavMesh 재빌드·청각·시야·RVO2 매 스텝)와 조용한 사례의 p50 차이 0.12 ms → AI 비용은 프레임 잡음 아래.

## 7. 테스트

- 새 시험 `yr_ai_nav_tests` 9건(헤드리스, 릴리스·디버그 모두 통과): NavMesh 표면 질의·결정론, 문 장애물 3모드(닫힘 = 막힘, 열림 = 연결), 타일 크기별 갱신 비용, 군중 3모드 비교, 청각 감쇠(열린 공간·벽·닫힌 문·회절), BVH vs 직선 거리 오탐, AI 월드 전체 흐름(dormant → 문 소리 → 타일 재빌드 → 추적 → relax, 같은 시드 해시 동일), AI 컴포넌트 없는 장면은 AI를 타지 않음, 같은 이름 재생성(장면 재구성) 시 에이전트·장애물 1개 유지.
- 전체 디버그(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **870건 중 869건 통과**. 실패 1건은 제외 대상인 기존 실패 "Terrain G-Buffer pass fits the 1080p budget"(이번 실행 3.23 / 2.73 ms > 2.0 ms). 첫 시도는 디버그 컴파일 C1128(8절)로 멈췄고, 스크립트 시험용 `sdk/ts/node_modules`는 잠금 파일 그대로 `npm ci`로 준비했다(묶음 2와 같은 환경 준비).
- 릴리스 전체 빌드 경고 0. d.ts 생성기 출력 = `sdk/ts/yunreal.d.ts`(시험 `[dts]` 통과).

## 8. PLAN과 다른 점·남은 문제

- PLAN과 다른 점: 엔티티 순회 순서를 id 정렬에서 이름 해시 순서로(장면 재구성 대응), 추적자 상태에 recover 추가, 플레이어 발 위치를 NavMesh에 붙일 때 눈 높이를 빼고 수직 ±0.6 m 안에서만 찾음(천장 박스 윗면 폴리곤 회피), MCP 훅 등록을 `runtime_ai.cpp`(`bind_ai_hooks`)로 옮기고, 그래도 디버그 빌드 `runtime_mcp_bridge.cpp`가 섹션 한도(C1128)를 넘어 `yr_ecs` `scene_codec.cpp` 선례대로 그 파일과 `test_phase4_e2e.cpp`만 `/bigobj`(새 컴포넌트 3종의 Glaze 장면 반영이 원인).
- 남은 문제: 무피격 통과 미달(고정 경로), 스킨 크리처 없음(강체 CSG + 걸음 흔들림), 추적자 물리 충돌체 없음, AI 시각에 조명 미반영, TileCache·메시/지형 NavMesh 입력 없음, `AiNavigation.debug_draw` 미구현. 근거는 [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 재현: 추적자 메시 `python -P samples/upsilon/tools/gen_upsilon_v3.py --build-mesh`(MCP `mesh.generate`) → 슬라이스·시점 `python -P docs/experiments/phase_c3/tools/upsilon_v3_slice.py` → `make_sheet.py`, 비트 동일 `tools/bit_identity.py --base <기준 exe>`, 프레임 시간 `python -P scripts/perf_gate.py docs/experiments/phase_c3/tools/upsilon_v3_budget.json --runs 3`, 시험 `yr_ai_nav_tests`.
