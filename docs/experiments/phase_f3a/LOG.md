# Phase F3-A(항목 229) 기록 — 모듈러 룸-도어 레벨 생성기 + 서브시스템 인스펙터

- 계획: [`PLAN.md`](PLAN.md). 한계·미달: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 수치 원본: [`results/verify_f3a.json`](results/verify_f3a.json), [`results/perf_gate_d12.txt`](results/perf_gate_d12.txt), [`results/perf_gate.txt`](results/perf_gate.txt).
- 시각 검증 캡처: [`shots/`](shots/) 및 오너 보관 원본 `C:\Users\yph20\AppData\Local\YunReal\phase_f3_shots\`.
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 릴리스(`windows-msvc-release`) 및 디버그(`windows-msvc-debug`).

## 결론

| 범위 | 판정 | 핵심 수치 |
| :--- | :--- | :--- |
| `engine/level_gen`(`yr_level_gen`, Layer 2) | 채택 | 10~16방 결정론 조립 `0.13~0.28 ms`, 씬 빌드 `3.71~7.05 ms`, 겹침 0(셀·AABB), BFS 도달 100%, Recast/Detour NavMesh 전 방 경로 100%, Jolt 바닥/문통과 레이캐스트 100%, 동일 시드 `layout_hash`·엔티티 수·JSON 비트 동일 |
| `engine/inspector`(`yr_inspector`, Layer 1) | 채택 | 기본 꺼짐(어댑터 0·프레임 훅 0 → 0 비용), 8종 서브시스템·92개 속성 실시간 조회/수정, 100회 연속 스냅샷 p50 `0.0786 ms` / p99 `0.1701 ms`, 해제 시 즉시 0 비용 복귀 |
| 가드레일(0픽셀·Vulkan·`perf_gate`·디버그 시험) | 통과 | 기본 꺼짐 0픽셀(921,600/921,600 바이트 동일), Vulkan 검증 오류 `0`, `pathd_d12` `perf_gate` PASS(p50 `7.34~7.40 ms` ≤ 15.0 ms), 디버그 전체 시험 `1004/1004` 통과, `/W4 /WX` 경고 `0` |

## 1. 모듈러 룸-도어 레벨 생성기(`engine/level_gen`, MCP `level.generate_modular`)

설계: `BenPyton/ProceduralDungeon`(MIT)의 방 청크·문 소켓·점유 그리드·백트래킹·미연결 문 실벽 마감 **패턴만** 참고해 C++23으로 처음부터 구현했다(코드 복사 없음). Layer 2(`yr_core`·`yr_ecs`만 공개 참조, `glaze` PRIVATE).

- **방 청크·문 정책**: 기본 내장 8종 팔레트(`start_hub`, `corridor_straight`, `corridor_corner`, `corridor_t`, `junction_cross`, `chamber_small`, `chamber_large`, `goal_vault`) + 커스텀 JSON 템플릿. 문 소켓 타입(`standard`/`wide`/`security`) 호환 정책(`typed`/`any`), 인접 동일 템플릿 금지 옵션, 챔버 간 복도 선호 가중치, 목표 방 최소 깊이(`min_goal_depth`), 루프 확률(`loop_probability`).
- **결정론 및 0-겹침**: 플랫폼 독립 `splitmix64` PRNG와 정수 3D 점유 그리드로 배치 시 O(1) 겹침 차단, 막다른 길 시 백트래킹, 완료 후 독립 검증기(`verify_layout`)로 셀 겹침·월드 AABB 겹침·문 정렬·BFS 도달·목표 방 존재를 재확인하고 64비트 FNV-1a `layout_hash`를 계산한다.
- **3D 씬 조립 및 물리/내비게이션 1:1 정합**:
  - 공유 경계 벽은 캐노니컬 에지 키 `(x, y, z, along_x)`로 1회만 방출해 중복 콜라이더와 Z-fighting을 제거했다.
  - 정적 박스 콜라이더 부모(`Transform.scale = {1,1,1}`, `RigidBody = static`, `Collider.half_extents`) + 시각 `procedural://cube` 자식(`scale = 2 * half_extents`) 구조로 `PhysicsWorld`(Jolt)와 `AiWorld`(Recast/Detour)와 렌더 메시가 0.000 mm 오차로 일치한다.
  - 문이 연결된 벽에는 좌/우 잼 + 상단 린텔로 보행 가능 개구부(기본 `1.8 m × 2.4 m`, `wide` `2.25 m × 2.4 m`)를 열고, 천장 모드 `solid`(1인칭 실내) / `open`(탑다운 조감)을 지원한다.

### 실측 결과(`results/verify_f3a.json`, 릴리스, Vulkan 검증 ON)

| 실행 태그 | 시드 | 방 / 문 | `layout_hash` | 조립 / 씬 빌드 | 겹침(셀/AABB) | NavMesh 폴리곤 / 빌드 | 전 방 NavMesh 도달 | 시작→목표 경로 | Jolt 바디 / 바닥 / 문통과 |
| :--- | ---: | :---: | :---: | :---: | :---: | :---: | :---: | ---: | :---: |
| `seed42_solid` | 42 | 10 / 9 | `13832563076610609186` | `0.274` / `4.883 ms` | `0 / 0` | `148` / `30.12 ms` | `10 / 10` | `33.70 m` | `109` / `10/10` / `9/9` |
| `seed42_open` | 42 | 10 / 9 | `13832563076610609186` | `0.128` / `3.786 ms` | `0 / 0` | `83` / `18.01 ms` | `10 / 10` | `33.70 m` | `99` / `10/10` / `9/9` |
| `seed101_open` | 101 | 12 / 11 | `5657003771444967235` | `0.208` / `4.980 ms` | `0 / 0` | `111` / `21.50 ms` | `12 / 12` | `27.13 m` | `123` / `12/12` / `11/11` |
| `seed2026_solid` | 2026 | 16 / 15 | `11053644884823520757` | `0.284` / `7.053 ms` | `0 / 0` | `241` / `46.32 ms` | `16 / 16` | `29.60 m` | `165` / `16/16` / `15/15` |

- 동일 시드 2회 반복(`seed 42`): `layout_hash`·`entity_count(255)`·장면 JSON 완전 일치.
- 단위 시험(`tests/unit/level_gen/test_level_gen.cpp`, 6개 케이스 406 assertions): 20개 시드 연속 겹침 0·100% 도달, 문 정책 준수, 실제 Recast NavMesh + Jolt 충돌 검증 통과.
- 조립된 실내 레벨 렌더링(`1280×720`, Vulkan 검증 ON): p50 `4.353 ms`, 검증 오류 `0`.
- 캡처:
  - [`shots/f3a_level_seed42_interior.png`](shots/f3a_level_seed42_interior.png): 시작 허브 1인칭 시점, 연속 정렬된 문 개구부·린텔·문지방·기둥 확인.
  - [`shots/f3a_level_seed42_goal.png`](shots/f3a_level_seed42_goal.png): 목표 금고 방 에메랄드 조명·발광 비콘·보행 가능 단상 확인.
  - [`shots/f3a_level_seed42_overview.png`](shots/f3a_level_seed42_overview.png) / [`shots/f3a_level_seed101_overview.png`](shots/f3a_level_seed101_overview.png): 개방형 천장 탑다운 뷰, 시드별 서로 다른 비겹침 실내 구조 확인.

## 2. 서브시스템 인스펙터(`engine/inspector`, MCP `inspector.*`)

설계: `aquanox/SubsystemBrowserPlugin`(MIT)의 카테고리별 서브시스템 레지스트리·타입 메타데이터 기반 실시간 조회/수정 **패턴만** 참고해 C++23으로 구현했다(코드 복사 없음). Layer 1(`yr_core`만 공개 참조, `glaze` PRIVATE).

- **기본 꺼짐 0 비용**: `EngineRuntime::Impl::inspector_rt`는 `nullptr`로 시작하며 `render_frame()`·`step_simulation()` 어디에도 훅이 없다. 첫 `inspector.*` 호출 때만 지연 생성되고, 조회 시점에만 각 어댑터에서 스냅샷을 읽는다. `inspector.status {"enable": false}`로 즉시 해제할 수 있다.
- **등록 서브시스템(8종, 총 92개 속성)**:
  1. `physics`(Simulation): Jolt 바디/제약/최대 속도/해시/`step_ms`, 쓰기 가능 `gravity`(실시간 `PhysicsWorld::set_gravity` + 동적 바디 기상)·`render_interpolation`.
  2. `audio`(Audio): 보이스/음향 삼각형/RT60/차폐 통계, 쓰기 가능 `master_volume`·`acoustics`·`binaural`·`acoustic_rays`.
  3. `ai`(AI): NavMesh 타일/폴리곤/청각 통계, 쓰기 가능 `director_phase`·`tension`·`hearing_direct_only`.
  4. `weather`(Environment): 안개/바람/태양/입자 통계, 쓰기 가능 `enabled`·`state`·`intensity`·`transition_s`·`particles`·`particle_density`.
  5. `narrative`(Gameplay): 그래프 노드/발화/힌트/카메라 디렉터/텔레메트리, 쓰기 가능 `hint_idle_threshold_s`·`fire_node`.
  6. `coro`(Scripting): 코루틴 프레임/게임 시간/생존·완료·취소 수/틱 비용, 쓰기 가능 `time_scale`·`cancel_all`.
  7. `renderer`(Rendering): 해상도/프레임 CPU·GPU ms/드로우 수/Vulkan 검증 오류, 쓰기 가능 `exposure_ev`·`bloom_enabled`·`fog_density`·`taa_enabled`·`debug_view`.
  8. `scene`(World): 활성 씬 경로/엔티티 수/시뮬 시간/시드, 쓰기 가능 `fixed_dt`.
- **실측 결과**:
  - 100회 연속 전체 스냅샷(8종·92속성): p50 `0.0786 ms`, p99/max `0.1701 ms`.
  - MCP 일괄 수정(`inspector.set`, 11건 동시 적용): `11/11` 성공, Vulkan 검증 오류 `0`.
  - 시각 검증(`samples/03_vertical_slice/scenes/arena.yun.scene.json`, [`shots/f3a_inspector_before.png`](shots/f3a_inspector_before.png) → [`shots/f3a_inspector_after.png`](shots/f3a_inspector_after.png)): `weather.state=storm`+비 입자, `renderer.exposure_ev=0.8`+`fog_density=0.025`, `physics.gravity=[0, 6.0, 0]`(동적 상자 2개·구체가 공중 부양) 변화를 단일 프레임 비교로 육안 및 픽셀 차분(`99.9986%` 변경, 평균 RGB 차 `22.80`) 확인.

## 3. 가드레일 검증

- **기본 꺼짐 0픽셀(비트 동일)**: `inspector`·`level_gen` 미호출 세션과 별도 클린 세션 비교에서 `921,600/921,600` 픽셀 0차이, PNG SHA-256 바이트 동일(`same_bytes: true`).
- **Vulkan 검증 레이어**: `verify_f3a.py` 전 구간 `validation_errors == 0`.
- **디버그 전체 시험(`windows-msvc-debug`)**: 전체 `1004/1004` 통과(신규 `yr_inspector_tests` 25 assertions, `yr_level_gen_tests` 406 assertions, `yr_runtime_tests "[phase-f3a]"` 45 assertions, `third_party_licenses_check` 포함).
- **`perf_gate`(1080p, 3회 중앙값, 릴리스)**:
  - `pathd_d12_player`: **PASS** — p50 `7.40 ms` (≤ 15.0), p99 `10.50 ms` (≤ 25.0), p99/p50 `1.43` (≤ 1.8), hitch `0.00%`, heap p99 `2946` (≤ 9000), `pipelines_steady 0`, `validation_errors 0`.
  - `pathd_d12_review_cam`: **PASS** — p50 `7.34 ms`, p99 `11.10 ms`, p99/p50 `1.51`, hitch `0.00%`, heap p99 `2911`, `pipelines_steady 0`, `validation_errors 0`.
  - 참고: 워크트리에 미추적 CC0 에셋이 없는 MS1 3종(`coast`/`canyon`/`meadow`)의 `p99_over_p50` 비율 한계는 [`IMPOSSIBLE.md`](IMPOSSIBLE.md)에 정량 기록했다.
