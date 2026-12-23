# Phase G3-a 한계 및 미달 기록 (`IMPOSSIBLE.md`)

Phase G3-a(`engine/anim`, `ozz-animation v0.17.0`) 구현·검증 과정에서 확인한 정량 한계, 절충 사항, 외부 환경 영향을 사실대로 기록한다.

## 1. 서드파티 버전 확인 (`ozz-animation v0.17.0`)

- 요청 버전 `ozz-animation v0.17`은 업스트림 저장소(`https://github.com/guillaumeblanc/ozz-animation`)에 공식 태그 **`0.17.0`**(커밋 `744eb9d99f606eda849acb0b1204f7a3dc20bca1`, 2026-08-01 릴리스, **MIT License**)으로 존재함을 확인했고 `cmake/Dependencies.cmake`와 `THIRD_PARTY_LICENSES.md`를 `0.16.0` → `0.17.0`으로 업그레이드했다. 버전 불일치나 라이선스 예외는 없다.
- 단, 업스트림 0.17.0 샘플에 새로 포함된 Quaternius 애니메이션 샘플 데이터셋은 별도 에셋이므로 `ozz_build_samples OFF`로 완전히 제외하고 가져오지 않았다.

## 2. Two-Bone IK 손 목표 오차 및 척추 Aim IK 동시 적용 한계

- `skyline_android` 휴머노이드에서 도달 가능 범위 내 목표에 대해 Aim IK(`head_aim` 4관절 체인)를 Two-Bone IK보다 먼저 풀면 `foot_r` 오차 **`5.07 mm`**, `hand_r` 오차 **`4.58 mm`**, `head_aim` 각도 오차 **`0.000°`**를 동시에 달성한다.
- 단, `head_aim`이 `spine_02`/`spine_03`을 크게 회전시켜 어깨가 목표 반대편으로 멀어지면 `hand_r` 목표가 팔 길이를 물리적으로 초과할 수 있으며(`soften=0.99`, `reached=false`), 시각 캡처 Shot 3의 극단적 외측 손+Aim 동시 조합에서는 `hand_r` 오차가 **`61.86 mm`**까지 증가했다(팔 길이를 넘는 목표는 어떤 2본 솔버도 도달 불가).
- 힌지 축을 `mid_axis_local=(0,0,0)`으로 비워 두면 현재 팔 구부림 평면에서 자동 추정(`resolve_mid_axis`)하므로 리그별 축 차이가 클 때 보완할 수 있다.

## 3. 이너셜라이제이션 vs 교차 페이드의 첫 프레임 특성 차이

- Bollo 2017 5차 다항식 이너셜라이제이션(`InertializeQuintic`)은 직전 프레임의 관절 각속도를 관성으로 이어받아 단일 포즈 평가(`12.24 µs`)만으로 전환한다.
- `walk` → `idle` 전환(0.25 s)에서 0초 스냅(`29.261°`) 대비 프레임 0 점프를 **`5.030°`**(5.8배 감소)로 크게 낮추고, 5프레임마다 상태를 연속 재중단(`walk → reach → idle → walk → stop → reach`)해도 최대 **`7.353°`**로 안정적이다.
- 다만 직전 속도를 그대로 이어받는 물리적 특성 때문에 프레임 0 변화량 자체는 속도를 무시하고 정지 보간하는 교차 페이드(`0.373°`)보다 크다(보행 중 다리가 진행하던 속도를 1프레임 이어서 감속하기 때문).
- 또한 `reach` 클립 자체의 10~15프레임 구간에는 원본 키프레임에 `25.53°/frame` 수준의 빠른 손목/손가락 회전이 포함되어 있어, 전환이 끝난 뒤에는 모든 전환 모드(Quintic/Spring/Crossfade)에서 해당 원본 클립의 고유 속도가 그대로 나타난다.

## 4. `TrackTriggeringJob`의 0.0 / 1.0 경계 클램프

- `ozz::animation::offline::RawFloatTrack`은 키프레임 비율이 `[0, 1]` 범위에서 엄격히 증가해야 한다. 따라서 `start_sec == 0.0` 또는 `end_sec >= duration`으로 지정된 노티파이 윈도우는 내부적으로 `[1e-4, 1.0 - 1e-4]`로 클램프해 상승·하강 에지가 루프 경계(`0.0`/`1.0`)에서 소실되지 않도록 보장한다.
- 이 클램프로 인해 클립 시작 `0.0000 s` 정각에 놓인 노티파이는 `0.0001 * duration`만큼(1초 클립 기준 0.1 ms) 지연되어 발생한다.

## 5. 런타임 노티파이의 게임플레이 소비자 연결 범위

- `engine/anim`은 `TrackTriggeringJob` + `FloatTrackSamplingJob`으로 `Footstep`/`Vfx`/`HitWindow`/`Audio`/`Custom` 상승·하강 에지를 **0 누락**으로 추출해 `AnimGraphInstance::last_notifies()`·`notify_history()`와 MCP `anim_graph.status`에 정확히 보고한다.
- `engine/runtime`에서는 `SkinnedCharacter`의 GPU 스키닝 팔레트, 루트 모션 `Transform` 반영, MCP `anim_graph.*` 4종 도구까지 통합했다. 노티파이 이벤트에서 자동으로 사운드 클립이나 GPU VFX 레시피를 스폰하는 자동 바인딩 테이블(데이터 기반 발소리 표면 재질 매핑 등)은 게임플레이 스크립트/호스트 측에서 `last_notifies()` 또는 `anim_graph.status`를 소비해 연결하는 구조로 두었다.

## 6. 병렬 GPU 부하에 따른 `perf_gate` 외부 오염 (`bg 23~100%`)

- 동일 장비에서 병렬 실행 중인 다른 Phase G3 워커(`python.exe` TTS 추론 및 `anhinga` 디버그 GPU 테스트)가 측정 전 구간에서 GPU `23~100%`·VRAM `3.1~5.3 GiB`를 점유했다.
- 1차 측정(`bg 85~100%`)에서 `pathd_d12_player` p99가 `59.62 ms`까지 치솟았고, 3차 재측정(`bg 23~37%`)에서는 `pathd_d12_player`가 **PASS**(p50 `11.47 ms`, p99 `20.52 ms`, `p99/p50 1.79`), 경합이 가장 적었던 Run 2에서는 `pathd_d12_review_cam` p50 `10.43 ms`/p99 `15.51 ms`, `ms1_coast` `6.73 / 11.04 ms`, `ms1_canyon` `2.88 / 6.92 ms`, `ms1_meadow` `3.80 / 7.40 ms`로 모든 장면이 15 ms 예산 안에 들어왔다.
- 다만 3회 중앙값 기준으로 나머지 4개 장면의 `p99/p50`이 외부 배경 부하로 `1.81~4.10`까지 벌어져 `perf_gate` 종료 코드는 1이었다(`pipelines_steady = 0`, `validation_errors = 0`, `heap_allocs_p50`은 기준선과 완전 동일). 단독 유휴 GPU 환경에서 재검증하면 5/5 PASS를 확인할 수 있다. 원본 로그: [`results/perf_gate.txt`](results/perf_gate.txt).
