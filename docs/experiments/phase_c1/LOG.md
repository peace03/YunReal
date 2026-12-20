# Phase C 묶음 1 (항목 194): 물리 코어·1인칭 촉각 상호작용·고정 타임스텝

- 기준 엔진: `origin/main` `8f7cf1f`. 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4.
- 계획: [`PLAN.md`](PLAN.md). 실패·미루기: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 도구: [`tools/`](tools/), 수치: [`results/`](results/), 캡처: [`shots/`](shots/). 원시 캡처·로그는 `out/`(git 제외)과 작업 트리 밖 `%LOCALAPPDATA%\YunReal\phase_c1_shots\raw`.
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `8f7cf1f` 릴리스 플레이어(`git archive` 사본).
- 원본 게임의 이름·에셋·레벨은 쓰지 않았다. 해저 기지 동선(복도 → 격벽 문 → 밸브실 → 단말기 방)과 상호작용 방식만 자체 그레이박스로 만들었다.

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| 1. Jolt 5.6 + 60 Hz 고정 스텝 + 렌더 보간 + 입력 래치 | **완료** | Jolt v5.5.0 → v5.6.0(MIT 고지·ADR 0001). `yr::FixedStepClock`(최대 8스텝, 0.1 s 클램프, 백로그 버림)과 `yr::InputLatch`(스텝 없는 프레임의 클릭·드래그 보존)를 플레이어 루프가 쓴다. 보간은 `--interpolate`로 켜며, 144 Hz 표시에서 프레임당 이동 표준편차 8.2 mm → 0.0006 mm |
| 2. `engine/physics_interact` | **완료** | 마우스 드래그 잡기(Jolt 6DOF 스프링 모터, 힘·속도 클램프, 이탈 거리 해제, 서브스텝 손 앵커 보간), 힌지 문·슬라이더 서랍·밸브(누적 회전수)·케이블 단자(거리 제약 + 소켓 스냅)·투척 소품(CCD). 167바디 스트레스에서 **폭발 0** |
| 3. 충돌음 → 오디오 | **완료** | 접촉 임펄스 → `proc:impact` 원샷(세기·크기·시드 양자화), 토큰 버킷 + 스텝당 3음. 닫힌 동적 문은 BVH 음향에서 `-35 dB` 벽. 메인 스레드 디스패치 **최대 0.077 ms**(첫 타격, 웜업 후), 웜 0.03~0.06 ms |
| 4. 우프실론 그레이박스 + 시야선 | **완료** | `samples/upsilon/upsilon_core.yun.scene.json`(엔티티 88, 메커니즘 7). MCP `level.sightline`(가시 비율·첫 가림체·화면 점유율·프레이밍), `interact.input`/`interact.status`/`physics.stats`. 닫힌 문이 단말기 시야를 가리고(가시 0, 가림체 `BulkheadDoor`), 열면 1.0 |

가드레일:
- **1080p p50 ≤ 15.0 ms(경로 D D12)**: 두 번 쟀다(perf_gate 3회 중앙값, player / review_cam).

  | 장면 파일 | 새 플레이어 p50 | 기준 `8f7cf1f` p50 | 새 p99 | 기준 p99 |
  | :--- | ---: | ---: | ---: | ---: |
  | 체인이 다시 저장한 d12(조용한 상태) | **13.45 / 13.36 ms** | 13.51 / 13.39 ms | 14.53 / 14.37 ms | 14.84 / 13.94 ms |
  | 커밋된 `forest_cabin_d12.yun.scene.json` | **13.39 / 13.43 ms** | 13.68 / 13.38 ms | 18.33 / 15.99 ms | 20.89 / 15.07 ms |

  p50 차이는 −0.29~+0.05 ms로 측정 잡음 범위다. 두 번째 측정은 기기가 덜 조용해 p99가 양쪽 다 올라갔다(기준도 같은 폭). 새 렌더 패스가 없어 GPU 영향은 0이다.
- **P99**: `scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam` 두 측정 모두 **2건 통과**(p99 예산 25 ms, p99/p50 새 ≤ 1.35·기준 ≤ 1.52, 정상 상태 새 파이프라인 0). [`results/perf_gate_pathd_new.json`](results/perf_gate_pathd_new.json), [`results/perf_gate_pathd_base.json`](results/perf_gate_pathd_base.json), [`results/perf_gate_pathd_committed_new.json`](results/perf_gate_pathd_committed_new.json), [`results/perf_gate_pathd_committed_base.json`](results/perf_gate_pathd_committed_base.json)
- **기능 꺼짐 = 비트 동일**: 기준 vs 새 플레이어, 경로 D D12 1080p `render.capture_aov` lit 48프레임, player·review_cam **0픽셀 차이**(두 장면 파일 모두). 새 플레이어 재실행끼리도 0픽셀. [`results/bit_identity.json`](results/bit_identity.json), 도구 [`tools/bit_identity.py`](tools/bit_identity.py)
- **검증 오류 0**: perf_gate(검증 레이어 켬) 경로 D 2건·우프실론 1건 모두 `validation_errors 0`.
- **제약 폭발 0**: 스트레스(167바디, 거친 드래그·끼임) 기본 설정 두 방식 모두 폭발 0, 최대 속도 12 m/s(클램프), 안정 뒤 활성 바디 0.
- **헤드리스 null 오디오 테스트 유지**: 새 오디오 테스트 2건 포함 `yr_physics_audio_tests` 통과(5절).
- **테스트 회귀 없음**: 전체 디버그 846건 중 실패는 기존부터 실패하던 지형 G-Buffer 2.0 ms 예산 시험 1건(5절).

## 1. Jolt 5.6과 고정 타임스텝

- Jolt는 CPM `v5.6.0`, `CROSS_PLATFORM_DETERMINISTIC` 유지. 5.6에서 캐릭터 가상 컨트롤러가 바닥 접촉 판정을 바꿔 기존 캐릭터 시험 두 건이 흔들렸다 → `mCharacterPadding 0.005`, 내려가기 허용 6(이전 기본과 같은 동작)으로 맞췄다. 결정론 해시 시험은 그대로 통과.
- `FixedStepClock`: 144 Hz 프레임에서 스텝 0~1개, 2 s 멈춤은 0.1 s(6스텝)로 잘리고 `max_steps`를 넘는 백로그는 버린다(죽음의 나선 방지). 일시정지(time_scale 0)는 백로그를 비운다.
- `InputLatch`: 한 스텝 안에 눌렀다 뗀 클릭도 다음 스텝의 `pressed`/`released`로 남는다. 한 프레임에 스텝이 여럿이면 드래그량을 고르게 나눈다(누름은 첫 스텝만).
- **대안 3. 렌더 보간 끔 vs 켬**(60 Hz 시뮬, 144 Hz 표시, 1 m/s 등속, 574프레임): [`results/interp_jitter.json`](results/interp_jitter.json)

  | | 프레임당 평균 이동 | 표준편차 | 멈춘 프레임 |
  | :--- | ---: | ---: | ---: |
  | 끔(최근 스텝 그대로) | 6.92 mm | 8.21 mm | 58.5 % |
  | 켬(lerp(이전, 최근, α)) | 6.94 mm | 0.0006 mm | 0 % |

  켜면 한 스텝(16.7 ms) 늦게 보이는 대신 움직임이 고르다. 보간은 `render_frame` 동안만 Transform을 바꾸고 끝나면 되돌린다. 런타임 시험이 보간 켬/끔 시뮬레이션 상태 해시가 같고 렌더 뒤 Transform이 복원되는 것을 확인한다. 기본은 꺼짐(기존 플레이어와 같음).

## 2. 촉각 상호작용(`yr_physics_interact`, L2)

- 레이어: `yr_physics`에만 의존(L2). ECS 연결(`Interactable`·`Interactor`)은 `InteractionWorld`가 하고, 런타임(L4)이 스텝 앞뒤로 부른다.
- **대안 1. 잡기 방식**: (A) Jolt 6DOF 스프링 위치 모터 + 키네마틱 손 바디 vs (B) 직접 PD 힘. 스트레스 = 167바디 더미에 잡은 상자를 거칠게 끌고 벽에 끼우기, 릴리스 빌드. [`results/grab_stress.jsonl`](results/grab_stress.jsonl)

  | 방식 | 폭발 스텝 | 최대 속도 | 평균 추종 오차 | 스텝 평균 / 최대 | 안정 뒤 활성 |
  | :--- | ---: | ---: | ---: | ---: | ---: |
  | **A 스프링(기본)** | **0** | 12.0 m/s | **19.6 mm** | 0.058 / 0.50 ms | 0 |
  | B PD | 0 | 12.0 m/s | 94.4 mm | 0.056 / 0.77 ms | 0 |
  | A, 클램프 없음 | 124 | 129.6 m/s | 17.4 mm | 0.064 / 0.65 ms | 0 |
  | B, 클램프 없음 | 1918 | 430.0 m/s | 412.0 mm | 0.094 / 0.55 ms | 18 |

  결론: **A를 기본으로**. 같은 클램프에서 추종 오차가 1/5이고, 클램프를 빼도 덜 폭주한다. 폭발 0의 핵심은 방식이 아니라 힘·속도 클램프(최대 12 m/s)와 이탈 거리 해제다.
- **대안 2. 밸브 회전 누적**: 힌지 각(±π 래핑) 펼치기 2.9975회 vs 각속도 적분 2.9975회(목표 3회). 같은 값이라 의존이 적은 펼치기를 상태값으로, 적분은 시험용 대조로만 둔다.
- 메커니즘 시험(헤드리스): 문 한계·마찰 유지, 서랍 한계 정지, 케이블 소켓 스냅/뽑기, CCD 소품이 얇은 벽을 통과하지 않음, 정지 더미 섬 수면, 제약 바디 삭제 시 제약 제거.
- **실패한 경로 → 고침: 놓은 문이 되돌아 흔들림**. 처음에는 문을 밀고 놓으면 약 1 rad/s로 되돌아왔다. 원인: 손 목표가 문 경첩 원 밖으로 벗어나 스프링이 포화된 채 진동, 놓는 순간 그 속도가 남음. 고침: (1) 드래그 목표를 메커니즘 경로(문·밸브는 원, 서랍은 직선)에 투영하고 0.1 m 여유를 넘으면 잡은 오프셋을 다시 잡음, (2) 놓을 때 잡은 점 속도를 손 속도 + 0.05 m/s로 제한, (3) 우프실론 격벽 문 마찰 20. 결과: 놓은 뒤 30스텝 각도 변화 1.502 → 1.498 rad(시험 기준 < 0.05 rad).
- 플레이어: 왼쪽 버튼 = 잡기, 오른쪽 = 던지기. 잡은 동안 마우스 이동은 시선 대신 드래그로 간다(`interaction_captures_mouse`).

## 3. 충돌음과 음향

- 임펄스 추정 j = (1+e)·v_n / (1/m_a + 1/m_b)(접촉 리스너, 스텝 뒤 강한 순 배출, 스텝당 64개). 0.5 m 낙하 12.97 N·s, 2 m 25.09 N·s(√높이 비례와 일치).
- `proc:impact`: 유한 길이 절차 소스(노이즈 클릭 + 공진 모드 + 몸체 저음). 세기 12단계·크기 8단계 양자화, 길이가 끝나면 보이스 회수(누수 없음 시험).
- **메인 스레드 비용**(릴리스, 우프실론, `tools/impact_audio_cost.py`, [`results/impact_audio_cost.json`](results/impact_audio_cost.json)): 합성은 오디오 스레드에서 스트리밍되고 메인 스레드는 보이스 생성만 한다.

  | 상황 | 처음 구현 | 스텝당 3음 상한 + 웜업 |
  | :--- | ---: | ---: |
  | 프로세스 첫 타격 프레임 | 0.11~0.30 ms | **0.077 ms** |
  | 웜 타격 프레임(2음) | 0.03~0.08 ms | 0.03~0.04 ms |
  | 상자 12개 동시 낙하 최대 프레임 | 0.085 ms(4음) | 0.064 ms(3음) |
  | 타격 없는 프레임 | 0.0005 ms | 0.0003 ms |

  첫 측정에서 장면 로드 직후 4음이 한 프레임에 몰려 0.30 ms가 나왔다([`results/impact_audio_cost_before_step_cap.json`](results/impact_audio_cost_before_step_cap.json)은 상한 전 재측정). 고침: 충돌음이 켜지는 호출(장면 로드)에서 무음 보이스 하나로 첫 보이스 비용을 미리 치르고, 스텝당 강한 순 3음까지만 재생(나머지는 `impacts_limited`). 보이스당 약 0.02~0.03 ms라 최악 프레임이 0.1 ms 안에 든다.
- **문 음향 차단**: 활성 `Interactable` 문이 닫힘(|각| < 0.05 rad)이면 그 박스를 `closed_transmission_db`(기본 −35 dB) 벽으로 음향 BVH에 넣는다. 시험: 4 kHz RMS 닫힘/열림 = 0.000224 / 0.00663(−29.4 dB, 회절 경로 포함), 연 문 = 문 없음, 음향 삼각형 닫힘 12 / 열림 0.

## 4. 우프실론 그레이박스와 시야선

- 장면: `samples/upsilon/`(생성기 `tools/gen_upsilon.py`, 자체 회색 머티리얼, 스크립트 `fp_interact.ts`). 복도 → 격벽 문(힌지) → 밸브실(밸브·서랍·상자) → 단말기 방(케이블 단자). 시점 엔티티 4개.
- 프레임 시간(1080p, Player 카메라, 물리·상호작용·충돌음 켬): perf_gate 3회 **p50 2.51 ms, p99 3.92 ms**, 검증 오류 0. [`results/perf_gate_upsilon.json`](results/perf_gate_upsilon.json)
- 물리 CPU(릴리스, MCP 세션): 바디 37(동적 7), 제약 4, **스텝 0.022 ms**(30스텝 0.666 ms), 상호작용 접착 0.020 ms/스텝(잡는 중 포함). GPU 비용은 새 패스가 없어 0.
- MCP 1인칭 세션([`results/upsilon_session.json`](results/upsilon_session.json)): 문 앞으로 이동 → `interact.input` 잡기 + 30×dy −10, 20×dx −7 밀기 → 놓기. 이벤트 `grab_begin` → `opened`(0.89 rad) → `grab_end`, 30스텝 뒤 문 1.498 rad 유지, 잡는 중 힘 551 N(클램프 안).
- 시야선(64광선, 1920×1080, 문 닫힘/열림):

  | 경로 | 닫힘 가시 / 점유율 | 열림 가시 / 점유율 | 비고 |
  | :--- | :--- | :--- | :--- |
  | 입구 → 격벽 문 | 1.0 / 0.0043 통과 | 1.0 / 0.0004 실패 | 열린 문은 옆면만 보여 점유율 미달(의도된 결과) |
  | 문 앞 → 단말기 | **0.0**, 가림체 `BulkheadDoor` 실패 | **1.0** / 0.0019 통과 | 문이 시야를 막고 연다 |
  | 밸브실 → 밸브 | 1.0 / 0.0067 통과 | 같음 | |
  | 단말기 방 → 단말기 | 1.0 / 0.022 통과 | 같음 | |

  헤드리스 시험(`yr_runtime_tests "[phase-c1]"`)이 같은 경로를 닫힘/열림으로 확인한다([`results/sightline_door_closed.json`](results/sightline_door_closed.json), [`results/sightline_door_open.json`](results/sightline_door_open.json)).
- 캡처: [`shots/upsilon_sheet.png`](shots/upsilon_sheet.png)(시점 4개 + 1인칭 밀기 중·연 뒤 + 열린 문 앞). 원본 1080p는 작업 트리 밖 `C:\Users\yph20\AppData\Local\YunReal\phase_c1_shots\raw\`.

## 5. 테스트

- 새 시험: `yr_core_ecs_tests "[fixed-step]"` 3건, `yr_physics_audio_tests "[interact],[194],[stress]"` 11건(잡기 스트레스 포함), `yr_runtime_tests "[phase-c1]"` 4건(시야선 닫힘/열림, 문 잡고 밀기·이벤트·놓은 뒤 안정, 낙하 상자 충돌음, 보간 해시 동일·복원).
- 전체 디버그(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **846건 중 844건 통과**. 실패 2건 = 기존 지형 G-Buffer 2.0 ms 예산 시험(이 항목 전부터 실패), 그리고 `audio.list_procedural_presets` 개수 기대값(6 → 이 항목의 `impact` 프리셋으로 7). 후자는 기대값을 7로 고쳐 다시 통과시켰다.

## 6. 측정 중 문제

- **경로 D 체인과 MCP 경로 가드**: 에셋을 작업 트리 밖에 두고 정션으로 연결하면 `material.write`가 "Path is outside the allowed roots"로 실패한다(가드가 정션을 실제 경로로 풀어 허용 루트 밖으로 본다). 생성물 폴더와 `_dl`·`assets`를 git 제외 폴더로 작업 트리 안에 옮겨(같은 드라이브 이동) 체인을 다시 돌렸고, 측정 뒤 삭제했다.
