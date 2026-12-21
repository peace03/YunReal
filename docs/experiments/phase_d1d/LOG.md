# Phase D1-d(항목 208) 로그 — 내러티브·카메라 디렉터·텔레메트리·Skyline 42 수직 슬라이스

- 기준: `origin/main` `7d808e9`(D1-a·b·c·207 병합본). 세부 계획: [`PLAN.md`](PLAN.md). 미달·후퇴 근거: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 빌드: `windows-msvc-release`(측정·캡처), `windows-msvc-debug -Test`(전체 시험). 기준 실행 파일은 `7d808e9` 릴리스 빌드를 작업 트리 밖에 복사해 썼다.
- 장면: 오리지널 슬라이스 `Skyline 42` 4207호 인질 사건([`samples/skyline42/tools/gen_skyline42_d1d.py`](../../../samples/skyline42/tools/gen_skyline42_d1d.py)). `skyline42_d1d`(D1-d 켬), `_off`(D1-d 컴포넌트 전부 `enabled=false`), `_base`(D1-d 컴포넌트 없음). 인물(SN-4 "세이블", 테오 바르가, 미라 한, 경찰관)·대사·배치·색은 모두 자체 작성이다. 1920×1080, `yunreal_player --mcp`.
- 도구: [`tools/narrative_verify/`](../../../tools/narrative_verify/)(Z3·BFS 검증 CLI), [`tools/slice_playthrough.py`](tools/slice_playthrough.py)(MCP 스크립트 플레이), [`tools/slice_analysis.py`](tools/slice_analysis.py)(전/후 시트·시선·히트맵·Value Check), [`tools/ink_check.py`](tools/ink_check.py)(inkjs 컴파일·재생), [`tools/bit_identity.py`](tools/bit_identity.py), `scripts/perf_gate.py`. 원자료: [`results/`](results/), 캡처: [`shots/`](shots/).
- 측정 환경: 이번에는 다른 워커가 없었고, perf_gate 로그의 배경 GPU 사용률 `bg`는 모든 실행에서 0%였다.

## 1. 결론

| 항목 | 목표 | 측정 | 판정 |
| :--- | ---: | ---: | :---: |
| 슬라이스 그래프 소프트락 | 0 | **0**(BFS 39,407 상태·122,694 간선, Z3 CEGAR 3회 반복) | 통과 |
| 의도적 소프트락 시드 검출 | 100% | **6/6**(BFS·Z3 모두), 반례 6개 모두 재생해 막힘 확인 | 통과 |
| 무작위 변이체 정확도(BFS 정답) | — | **120/120 일치**, 거짓 음성 0, 거짓 양성 0(소프트락 8) | 통과 |
| 검증 CI 시간 | ≤ 10 s | 슬라이스 BFS **0.39 s**, Z3 **2.12 s**. 변이체 최대 Z3 7.13 s, BFS 1.09 s | 통과 |
| Ink 호환 내보내기 | 컴파일 | inkjs 2 **오류 0·경고 0**(78 ms), 투항·추락 경로가 파이썬 모델과 같은 결말 | 통과 |
| 카메라 벽 관통(스피어 캐스트) | 0 | 복도 시험 **0**(레이 캐스트 187), 슬라이스 7구간 모두 **0** | 통과 |
| 카메라 전환 팝 | — | 우선순위 스택 **0**(최대 0.154 m·0.84°) vs FSM 블렌드 트리 **2**(2.664 m) | 스택 채택 |
| 슬라이스 1080p(캐릭터 4) | p50 ≤ 15, p99 ≤ 25 ms | p50 **5.96~7.33 ms**, p99 **≤ 13.49 ms** | 통과 |
| 슬라이스 p99/p50 | ≤ 1.8 | 21개 구간 측정 중 **2개 초과**(1.82, 1.84), 나머지 ≤ 1.73 | 부분(IMPOSSIBLE 5) |
| 경로 D D12 1080p p50 | ≤ 15.0 ms | **13.20~13.61 ms**(perf_gate 3회) | 통과 |
| perf_gate P99 | 통과 | **PASS**(player p99 16.01, review_cam 15.72 ms). 기준 `7d808e9` 17.40·16.58 ms | 통과 |
| 끈 상태 비트 동일 | 0픽셀 | **27장 모두 0픽셀** | 통과 |
| 검증 오류 | 0 | 슬라이스·캡처·perf_gate·시험 모두 **0** | 통과 |
| 같은 입력 → 같은 내러티브 해시 | 같음 | 단위·런타임 시험에서 확인 | 통과 |
| 구간별 시야선(`level.sightline` pass) | 통과 | 스캔 샷 구간만 통과, 탐색 카메라 구간은 단서가 화면 0.2% 미만 | 미달(IMPOSSIBLE 4) |
| 기존 시험 | 통과 | 디버그 전체 **922/922**(`sdk/ts` `npm ci` 뒤, 7절) | 통과 |

- 채택: 자체 JSON DAG(원본) + Ink 내보내기, BFS를 CI 기본·Z3를 큰 그래프용 병행, 우선순위 스택 카메라 + 스피어 캐스트 스프링 암.
- 모든 새 기능은 기본 꺼짐이다. D1-d 컴포넌트가 없거나 꺼진 장면은 새 경로의 첫 검사에서 돌아가고 상태·질의·할당을 만들지 않는다.

## 2. 구현

| 위치 | 내용 |
| :--- | :--- |
| `engine/narrative`(L2, `yr_narrative`) | `narrative_graph`(DAG 검증, 상태 비트셋 + 정수 미터, FNV 해시, 발화 가능 판정, 이완 계획), `hint_blackboard`(3단계 에스컬레이션, 실패마다 문턱 ×0.8, 하한 0.4), `ink_export`, `camera_director`(우선순위 스택 + 비교용 `CameraFsm`, 스프링 암 스피어 캐스트·겹침 이분 탐색, 소프트 프로브 예측 당김, 요 지연), `telemetry`(동선·체류·시선 격자) |
| `engine/runtime/src/runtime_narrative*.cpp`, `runtime_camera_mcp.cpp` | ECS 연결: 스캔 드러남 → 단서 발화, 발화한 단서 엔티티의 `ForensicOverlay` 켬, 힌트 단계 2의 대상 강조(`Highlight`), 카메라 요청 스택·샷 엔티티, Jolt `cast_sphere`·`overlap` 콜백, 텔레메트리 10 Hz. `scene.patch` 뒤에도 카메라·텔레메트리 상태를 엔티티 이름으로 이어 받는다 |
| `engine/runtime/src/runtime_forensics.cpp`(D1-c) | 스캔 드러남에 `range_m` 거리 조건 추가(이전에는 거리 무제한이라 단서가 방 밖에서 발화했다) |
| `engine/physics` | `cast_sphere`·`overlap_sphere` 질의 |
| `engine/ai_bridge` | `character.condition` MCP 도구(D1-a 컨디셔너 노출, 이름·키·팔 각도·영향 수·최소 가중치·색 검증, 입력 `.json`·출력 폴더를 장면 루트로 제한) |
| ECS·스키마·d.ts | `NarrativeDirector`·`NarrativeClue`·`CameraDirector`·`CameraShot`·`GreyboxTelemetry` |
| MCP | `narrative.status`·`narrative.act`·`narrative.hint`·`narrative.export_ink`(`.ink`만, 장면 상대 경로만), `camera.status`·`camera.director`·`camera.telemetry`(`.json`만), `character.condition` |
| `tools/narrative_verify` | `nv_model`(C++ 의미와 같은 파이썬 모델), `nv_bfs`, `nv_smt`(Z3 BMC + CEGAR), `nv_mutate`(시드 6종·무작위·규모 확장), `narrative_verify.py`(CLI, 종료 코드 0/1/2), `test_narrative_verify.py` |
| 시험 | `tests/unit/narrative`(그래프·힌트·Ink·반례 고정본 재생, 카메라 복도·전환·끊긴 전환), `tests/unit/runtime/test_runtime_narrative.cpp`(모두 꺼짐 비트 동일, 스캔·발화·힌트·강조·Ink, 카메라 추적·벽·샷·`scene.patch` 연속성·텔레메트리), `tests/unit/ai_bridge/test_character_condition_tool.cpp` |

## 3. 내러티브 검증: Z3 CEGAR vs BFS

- 의미: 사실은 추가만 하고, 노드는 한 번만 발화한다. 미터 2개(`trust` 0~100, `minutes`). 소프트락은 결말 전의 도달 가능 상태 가운데 어떤 결말에도 갈 수 없는 상태다. Z3는 단계마다 원-핫 불리언 + QF_BV 미터로 BMC를 전개하고(반복 심화), 후보 상태가 결말에 도달하면 그 계획식으로 일반화해 차단한다. 부분 순서 축약을 쓴다.
- 슬라이스(노드 30, 결말 4): BFS 39,407 상태·122,694 간선·소프트락 0, 386 ms. Z3 소프트락 없음, 3회 반복, 2.12 s(식 구성 0.94 s 포함).
- 의도적 시드 6종(반례 길이 BFS / Z3, 시간 BFS / Z3):

| 시드 | 내용 | 반례 길이 | 시간 |
| :--- | :--- | ---: | ---: |
| `seed_lockout_terrace` | 휴대폰을 먼저 보면 테라스가 봉쇄된다 | 1 / 9 | 450 ms / 1.63 s |
| `seed_dead_timer` | 지연 선이 끊겨 저격 보고가 90분 뒤에만 온다 | 14 / 18 | 166 ms / 2.00 s |
| `seed_missing_setter` | 오타: `sniper_ready`를 세우고 결말은 `sniper_green`을 기다린다 | 14 / 19 | 371 ms / 1.59 s |
| `seed_trust_floor` | 신뢰도 하한 미달 고착 | 4 / 5 | 381 ms / 2.01 s |
| `seed_exclusive_clues` | 상호 배타 단서 | 0 / 2 | 6 ms / 1.44 s |
| `seed_reconstruction_gate` | 재구성 입력 누락 | 3 / 3 | 517 ms / 1.79 s |

- 반례는 모두 파이썬 모델과 C++ 그래프(`tests/unit/narrative/data/seed_counterexamples.json` 재생 시험)에서 막힘을 다시 확인했다. Z3 반례는 최단이 아니다(BFS는 최단).
- 무작위 변이체 120개(조건 추가·삭제): 소프트락 8개, BFS와 Z3 판정 120/120 일치, 거짓 음성·양성 0. 최대 시간 Z3 7.13 s, BFS 1.09 s.
- 규모 확장(독립 단서 사슬 k개, 잠금 있음/없음 쌍):

| k | 노드 | BFS 상태 / 시간 | Z3 시간 |
| ---: | ---: | ---: | ---: |
| 4 | 18 | 6,563 / 63~67 ms | 0.44~0.47 s |
| 5 | 22 | 59,051 / 0.75~0.81 s | 0.73~0.79 s |
| 6 | 26 | 531,443 / 9.2 s | 1.21~1.26 s |
| 7 | 30 | 시간 초과(3.3M 상태 넘음) | 1.85~2.06 s |
| 8 | 34 | 시간 초과(3.7~3.8M) | 2.65~2.85 s |
| 10 | 42 | 시간 초과(4.4~4.7M) | 4.98~5.24 s |
| 12 | 50 | 5M 상태 넘음 | 8.49~8.85 s |

- 판단: 슬라이스 크기(30 노드)에서는 BFS가 5배 빠르고 최단 반례를 주므로 CI 기본으로 둔다. 독립 사슬 5개(노드 22)부터 Z3가 따라잡고, 6개부터 BFS가 상태 폭발로 10 s를 넘는다. 큰 그래프는 `--engine z3`. 원자료: [`results/narrative_verify_mutants.json`](results/narrative_verify_mutants.json).

## 4. 내러티브 형식: 자체 JSON DAG vs Ink 런타임

- inkcpp는 넣지 않았다. 검증기가 원본 JSON을 직접 읽고, Ink 조건식을 SMT로 옮기는 비용을 피하기 위해서다. 호환은 내보내기로 증명했다.
- `narrative.export_ink`: 변수 33, knot 30, 선택지 28, 8,243 B([`results/skyline42_hostage.ink`](results/skyline42_hostage.ink)). inkjs 2(MIT, 작업 트리 밖 설치) 컴파일 78 ms, 오류 0·경고 0. 선택지 제목으로 경로를 재생하면 투항 경로(21선택)와 추락 경로(5선택) 모두 끝까지 가고 소프트락이 없으며, 같은 경로를 파이썬 모델에 넣은 결말과 같다([`results/ink_check.json`](results/ink_check.json)).

## 5. 카메라 디렉터

- 우선순위 스택: `explore` 0 < `scan` 10 < `dialogue` 20 < `cutscene` 30. 전환은 현재 실제 포즈에서 블렌드하고, 직선 경로가 막히면 컷한다. 전환할 때 암을 다시 심는다.
- 스프링 암: 피벗에서 원하는 위치로 반지름 r 구 스윕, 단단한 접촉은 즉시 당기고(관통 0), 프로브 반지름 0.45 m의 소프트 접촉은 4 m/s로 미리 당기며, 풀릴 때만 늘린다. 최종 위치가 겹치면 피벗 쪽으로 이분 탐색한다. 요는 90°/s로 지연한다.
- 단위 시험(`tests/unit/narrative/test_camera_director.cpp`):
  - 복도 모서리 스치기: 스피어 캐스트 관통 **0** vs 레이 캐스트 **187** 프레임. 팝 1회(급한 단단한 접촉, 최대 1.581 m), 소프트 프로브 없는 설정과 같다(IMPOSSIBLE 2).
  - 전환·끊긴 전환: 스택 팝 **0**(최대 0.154 m·0.84°) vs FSM 블렌드 트리 팝 **2**(최대 2.664 m). FSM은 이전 상태의 **목표** 포즈에서 블렌드를 시작해서 중간에 끊기면 튄다.
- 슬라이스(디렉터가 SN-4를 따라감, 구간별 통계):

| 구간 | 샷 | 프레임 | 관통 | 팝 | 컷 | 최대 이동 | CPU 최대 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| 현관 | explore | 120 | 0 | 0 | 0 | 0.07 m | 0.019 ms |
| 거실 | explore | 288 | 0 | 0 | 0 | 0.14 m | 0.022 ms |
| 주방 | explore | 290 | 0 | 2 | 0 | 0.43 m | 0.020 ms |
| 서재(힌트 포함) | explore → scan | 502 | 0 | 0 | 1 | 0.24 m·11.9° | 0.045 ms |
| 칸막이(재구성) | scan | 230 | 0 | 0 | 0 | 0.18 m | 0.013 ms |
| 테라스 | dialogue | 434 | 0 | 2 | 0 | 0.44 m | 0.023 ms |
| 대치 | cutscene | 72 | 0 | 0 | 1 | 0 | 0.009 ms |

- 소프트 프로브 예측을 넣기 전 같은 경로의 팝은 2/10/35/42(주방·서재·칸막이·테라스)였다. 남은 팝은 좁은 문틀을 지날 때 단단한 접촉으로 즉시 당기는 순간이다(관통을 막는 쪽을 택함).

## 6. 슬라이스: 전/후, 텔레메트리, 시선·Value Check

- 전 = `skyline42_d1d_base`의 고정 디자이너 뷰(힌트·디렉터 없음), 후 = `skyline42_d1d`(디렉터 카메라·힌트·텔레메트리). 같은 스크립트(SN-4 보행 → 구간마다 스캔 → 행동)로 7구간을 돈다.
- 진행: 현관 `c_door_log` → 거실 `c_phone` → 주방 `c_notice`·`c_blood`·`c_insulin` + 추론 3 → 서재 100 s 정체 → 힌트 단계 2 `c_glass`("유리 칸막이를 보라", 칸막이 강조, 스캔 샷이 칸막이를 비춤) → `c_casing`·`c_glass`·`c_photo`·`d_daughter` → 칸막이 `r_trajectory` → 테라스 `e_terrace_open` + 대화 6(신뢰도 95) → 대치 `end_surrender`. 980 프레임, 시뮬레이션 32.7 s, 검증 오류 0.
- 1080p(구간마다 120 프레임, 후 / 전, ms):

| 구간 | p50 | p99 | p99/p50 |
| :--- | ---: | ---: | ---: |
| 현관 | 6.03 / 6.06 | 9.58 / 8.86 | 1.59 / 1.46 |
| 거실 | 6.01 / 6.00 | 10.31 / 9.05 | 1.72 / 1.51 |
| 주방 | 6.03 / 5.66 | 9.26 / 7.40 | 1.53 / 1.31 |
| 서재 | 5.96 / 5.91 | 8.79 / 10.64 | 1.48 / 1.80 |
| 칸막이 | 7.33 / 6.99 | 13.49 / 10.00 | **1.84** / 1.43 |
| 테라스 | 6.92 / 6.99 | 10.27 / 9.39 | 1.48 / 1.34 |
| 대치 | 6.95 / 7.04 | 12.04 / 10.81 | 1.73 / 1.53 |

  - 첫 실행([`results/slice_after_run1.json`](results/slice_after_run1.json))은 p50 6.21~7.49 ms, 주방 p99/p50 1.82가 한 번 넘었다. 2차 실행은 모두 1.72 이하였다. 세 번 중 두 번 한 구간이 넘었고, 넘은 구간이 매번 다르다(IMPOSSIBLE 5).
- 텔레메트리([`results/telemetry_slice.json`](results/telemetry_slice.json)): 63.5 s, 표본 552, 시선 적중 423, 동선 22.7 m, 위치별 체류 현관 7.7·거실 13.7·주방 6.7·서재 24.5·테라스 11.0 s. 서재 체류가 가장 길다(힌트 전 정체 구간). `scene.patch`(Value Check 전환)를 지나도 기록이 끊기지 않는다.
- 히트맵: `shots/d1d_heatmap_dwell.jpg`(체류 + 동선), `shots/d1d_heatmap_gaze.jpg`(시선 적중 셀).
- 시선 5원칙(핵심 대상, [`results/slice_gaze.json`](results/slice_gaze.json)):
  - 휘도 대비 ΔL\*(대상 vs 주변): 현관 14.4, 거실 13.6, 주방 24.3, 서재 **20.4(전 1.1)**.
  - 가시 비율: 서재 사진 **1(전 0, 고정 뷰에서 가려짐)**, 나머지 1.
  - 프레이밍·점유율: 칸막이 스캔 샷 **centered 35.7%(전 13.1%)**. 탐색 카메라 구간의 작은 단서 소품은 0.01~0.18%로 `level.sightline` 기준 0.2%에 못 미친다(전도 같다, IMPOSSIBLE 4).
  - 채도 돋보임 백분위 0.9998~1.0(단서 재질이 장면에서 가장 채도가 높다).
  - 움직임·소리: 힌트 단계 2의 강조 테두리와 스캔 샷 전환으로 대신한다(소리 없음).
- Value Check: 파이썬 L\* 계산이 엔진 `PostProcessVolume.debug_view` 1 캡처와 같은지 확인했다. 평균 |ΔL\*| 전 0.26~0.72(6개 뷰), 후 0.52(디렉터 카메라). 시트 `shots/d1d_value_check.jpg`.

### 6.1 캡처(사본 `%LOCALAPPDATA%\YunReal\phase_d1d_shots\`)

| 파일 | 내용 |
| :--- | :--- |
| `d1d_0_foyer_before_after.jpg` | 현관: 고정 뷰 / 디렉터 탐색 + 출입 기록 단서 |
| `d1d_1_living_before_after.jpg` | 거실: 휴대폰 단서 |
| `d1d_2_kitchen_before_after.jpg` | 주방: 통지서·혈흔·인슐린 펜 |
| `d1d_3_study_before_after.jpg` | 서재: 사진(전에는 가려짐) |
| `d1d_3_study_hint_before_after.jpg` | 서재 힌트 단계 2: 칸막이 강조 + 스캔 샷 |
| `d1d_4_partition_before_after.jpg` | 칸막이: 재구성 궤적 + 스캔 샷 |
| `d1d_5_terrace_before_after.jpg` | 테라스: 대화 어깨 너머 샷 |
| `d1d_6_standoff_before_after.jpg` | 대치: 컷신 샷 |
| `d1d_heatmap_dwell.jpg`·`d1d_heatmap_gaze.jpg` | 그레이박스 텔레메트리 |
| `d1d_value_check.jpg` | Value Check(엔진 `debug_view` 1) |

## 7. 비트 동일·perf_gate·시험

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), 1080p `lit`, 48 프레임): 기준 `7d808e9` vs 새 릴리스 — 경로 D D12(player, review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c(포렌식 컴포넌트 전부 켬) 각 2시점 = 12장 + 새 릴리스 재실행 12장 + 슬라이스 `_off` vs `_base` 3시점 = **27장 모두 0픽셀**.
- perf_gate `pathd_ms1` 3회, 검증 레이어 켬([`results/perf_gate_new.log`](results/perf_gate_new.log), 기준 [`results/perf_gate_base_7d808e9.log`](results/perf_gate_base_7d808e9.log)): 새 player p50 13.49 / p99 16.01 ms, review_cam 13.44 / 15.72 ms, **PASS**. 같은 시각 기준 실행 player 13.64 / 17.40, review_cam 13.52 / 16.58 ms. 경로 D 에셋은 `prepare_path_d.ps1` + D7~D12 체인으로 git 제외 폴더에 다시 만들어 측정하고 지웠다.
- 시험: `yr_narrative_tests` 470 단언 / 12 사례, 런타임 `[208]` 503 단언 / 3 사례, 런타임 `[forensics]` 225 / 2, ai_bridge `[208]` 통과(디버그, 검증 레이어 켬). 파이썬 `tools/narrative_verify/test_narrative_verify.py` 7 시험 통과(5.6 s), CLI `--engine both` 종료 코드 0(BFS 0.47 s, Z3 2.57 s).
- 디버그 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **922/922 통과**. 1차 실행은 870 통과·52 실패였는데, 실패 52건은 모두 TypeScript 스크립트·번들러·d.ts 시험이고 이 작업 트리에 `sdk/ts/node_modules`가 없어서였다. `npm ci` 뒤 `ctest --rerun-failed`로 52/52 통과. 지형 G-Buffer 2.0 ms 기존 실패는 이번에는 나오지 않았다.

## 8. 재현

```powershell
# 빌드
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 소프트락 검증(z3-solver가 있는 파이썬)
python tools/narrative_verify/narrative_verify.py samples/skyline42/narrative/skyline42_hostage.yun.narrative.json --engine both
python tools/narrative_verify/nv_mutate.py samples/skyline42/narrative/skyline42_hostage.yun.narrative.json --out docs/experiments/phase_d1d/results/narrative_verify_mutants.json --scale 1,2,3,4,5,6,7,8,10,12
python -m unittest tools/narrative_verify/test_narrative_verify.py
# 슬라이스 장면 재생성·플레이·분석
python samples/skyline42/tools/gen_skyline42_d1d.py
python -P docs/experiments/phase_d1d/tools/slice_playthrough.py --kind after
python -P docs/experiments/phase_d1d/tools/slice_playthrough.py --kind before
python -P docs/experiments/phase_d1d/tools/slice_analysis.py
# Ink 호환(작업 트리 밖에 npm i inkjs)
python -P docs/experiments/phase_d1d/tools/ink_check.py --inkjs <inkjs 폴더>
# 끈 상태 비트 동일(기준 7d808e9 릴리스 실행 파일)
python -P docs/experiments/phase_d1d/tools/bit_identity.py --base <7d808e9 yunreal_player.exe>
# perf_gate(경로 D 에셋 준비 뒤, GPU가 조용할 때)
python scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3
```
