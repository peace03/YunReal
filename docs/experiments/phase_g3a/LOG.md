# Phase G3-a 기록 — `ozz-animation v0.17.0` AnimGraph 및 노티파이 (`engine/anim`)

- 기준 커밋: `origin/main` (`597f262`, Phase G2 통합 검증 포함).
- 한계·미달: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- `perf_gate` 원본 로그: [`results/perf_gate.txt`](results/perf_gate.txt).
- 시각 검증 캡처:
  - 포트폴리오용 대표 JPG 4종: [`shots/`](shots/)
  - 오너 보관 원본 PNG 4종(삭제 금지): `%LOCALAPPDATA%\YunReal\phase_g3_shots\g3a_*.png`
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 19.51(`windows-msvc-release`·`windows-msvc-debug`), Vulkan SDK 1.4.363.1 검증 레이어 활성.

## 요약 및 가드레일 판정

| 항목 | 판정 | 핵심 수치·결과 |
| :--- | :--- | :--- |
| 서드파티 버전·라이선스 확인 | 통과(허용 라이선스) | `guillaumeblanc/ozz-animation` **`0.17.0`**(커밋 `744eb9d9`, 2026-08-01, **MIT License**) 확인 및 `0.16.0` → `0.17.0` 업그레이드. 샘플 에셋(`ozz_build_samples OFF`) 미포함. `THIRD_PARTY_LICENSES.md` 갱신 및 `third_party_licenses_check` PASS |
| `engine/anim` (`yr_anim`, Layer 2) | 채택 | 1D/2D Delaunay 무게중심 블렌드 스페이스·위상 동기화, Bollo 2017 5차 다항식·임계 감쇠 스프링 이너셜라이제이션, 상·하체 본 마스크(`BlendingJob` SIMD 가중치)·가산 레이어(`AdditiveAnimationBuilder`), 모델 공간 Two-Bone IK(`IKTwoBoneJob` v0.17 NaN-안전 soften)·다관절 Aim IK(`IKAimJob`), `MotionExtractor`/`MotionBlendingJob` 루트 모션, `AnimationBuilder::iframe_interval` IFrame 키 탐색, `TrackTriggeringJob`+`FloatTrackSamplingJob` 에지 노티파이(0 누락). `yr_anim_tests` **10/10 통과(15,944 assertions)**, 기존 `yr_anim_vfx_tests [ozz]` **5/5 통과(18,305 assertions)** |
| 기본 꺼짐 0비용·0픽셀 | 통과 | `anim_graph.attach`를 호출하지 않은 `SkinnedCharacter`는 `anim_graph == nullptr`로 기존 `CharacterAnimator` 경로를 그대로 실행. 헤드리스 반복 렌더 PNG 바이트 100% 동일(**0픽셀 차이**), Vulkan 검증 오류 **0** |
| `perf_gate` (1080p, 3회 중앙값) | 병렬 GPU 경합(`bg 23~37%`) 중 `pathd_d12_player` **PASS** | `pathd_d12_player` p50 **11.47 ms**(≤ 15.0)·p99 20.52 ms·p99/p50 1.79 PASS; 비오염 회차(run 2) 전 5종 p50 **2.88~11.33 ms**, `pipelines_steady 0`, `validation_errors 0`, `heap_allocs_p50` 기준선과 100% 동일(`2574/1755/1665/1648`). 병렬 G3 워커(`python.exe`·`anhinga`) GPU 점유에 의한 p99 변동은 `IMPOSSIBLE.md` 6절 기록 |
| 오디오 드롭 & BVH 스텔스 청각 | 통과 | `[audio]` 39건(2,357,449 assertions) 오디오 스레드 드롭 **0** / `[hearing]` BVH 스텔스 청각 오탐 **`0/81`** (`heard_bvh=0`, `heard_direct=81`) |
| 디버그 전체 시험 & 경고 | **1,090/1,090 통과** | 리베이스 후 전체 디버그 `ctest` 통과, `/W4 /WX` 경고 **0**, Vulkan 검증 오류 **0** |

## 1. 서드파티 버전·라이선스 실사

- **ozz-animation (`guillaumeblanc/ozz-animation`)**: 공식 태그 **`0.17.0`**(커밋 `744eb9d99f606eda849acb0b1204f7a3dc20bca1`, 2026-08-01, **MIT License**, `Copyright (c) 2020 Guillaume Blanc`) 존재를 확인하고 `cmake/Dependencies.cmake`와 `THIRD_PARTY_LICENSES.md`를 `0.16.0` → `0.17.0`으로 갱신했다.
- v0.17.0에서 추가/수정된 핵심 기능 검증:
  - `ozz::animation::GetRestPoseModelSpace(*skeleton)`: `skyline_android` 59관절에서 기존 `CharacterRig::rest_model()`과 오차 `< 1e-4 m` 일치.
  - `ozz::animation::IKTwoBoneJob` NaN-안전 `soften`: `soften ∈ {0.0, 0.25, 0.85, 0.99, 1.0}` 및 체인 길이 5배 초과 목표에서 NaN **0건**.
  - 샘플 데이터셋(Quaternius)은 `ozz_build_samples OFF`로 제외했다.

## 2. 구현 구성

### 2.1 `engine/anim` (`yr_anim`, Layer 2)
- 공개 헤더(`engine/anim/include/yunreal/anim/`)에 `ozz` 헤더를 노출하지 않고 C++23 애그리게이트 구조체(Glaze 자동 직렬화) + `yr::Result<T>` 계약을 유지한다.
- **`anim_asset.hpp` / `src/anim_asset.cpp`**: `AnimLibrary` — `SkeletonBuilder` + v0.17 `GetRestPoseModelSpace`, `AnimationBuilder::iframe_interval`(기본 `0.5 s`)로 IFrame 탐색 키 생성, `MotionExtractor`로 루트 관절 XZ 이동·Y 회전을 `Float3Track`/`QuaternionTrack`으로 분리하고 인플레이스 클립 베이크, `AdditiveAnimationBuilder` 선택 가산 클립 생성, `TrackBuilder`로 노티파이 `FloatTrack` 컴파일.
- **`blend_space.hpp` / `src/blend_space.cpp`**:
  - `BlendSpace1D`: 정렬된 1D 샘플 간 선형 가중치 + 위상 동기화(`effective_duration_sec`).
  - `BlendSpace2D`: Bowyer-Watson Delaunay 삼각분할, 내부 점 무게중심(barycentric) 가중치, 볼록 껍질 외부 점의 최근접 경계 선분 투영, 공선(collinear) 폴백. 평가 시 동적 할당 0.
- **`inertialization.hpp` / `src/inertialization.cpp`**:
  - Bollo(2017) 5차 다항식(`InertializeQuintic`) — 직전 2프레임 포즈 차분으로 선형/각속도 오프셋을 구하고 오버슈트 방지 `t1`/`a0` 클램프로 $C^2$ 감쇠. 단일 포즈 평가로 전환 완료 시 비용 0.
  - 임계 감쇠 스프링(`InertializeSpring`) 및 비교 기준 교차 페이드(`Crossfade`) 함께 제공. 전환 도중 연속 재중단 시 현재 이너셜라이즈 포즈와 속도를 그대로 이어받아 팝 없이 전환.
- **`bone_mask.hpp` / `src/bone_mask.cpp`**: 서브트리 마스크(`spine_01=0.25`, `spine_02=0.60`, `spine_03/팔/머리=1.00`), 보수 하체 마스크(`invert_bone_mask`), `BlendingJob::Layer::joint_weights`(SIMD `SimdFloat4`) + 가산 레이어(`BlendingJob::additive_layers`).
- **`ik_solver.hpp` / `src/ik_solver.cpp`**: `ozz::animation::IKAimJob`(다관절 척추→목→머리 체인, 단계별 `LocalToModelJob` 갱신) 및 `ozz::animation::IKTwoBoneJob`(발·손 모델 공간 2본 IK, 스크래치 버퍼 재사용으로 정상 상태 힙 할당 0). `AnimGraphInstance`는 Aim IK를 Two-Bone IK보다 먼저 풀어 척추 회전이 손/발 목표 고정을 끌고 가지 않도록 구성했다.
- **`root_motion.hpp` / `src/root_motion.cpp`**: `Float3TrackSamplingJob`·`QuaternionTrackSamplingJob`으로 다중 루프·역재생 경계를 포함한 로컬 루트 델타를 샘플링하고 `ozz::animation::MotionBlendingJob`으로 활성 레이어 가중치 블렌딩.
- **`notify_track.hpp` / `src/notify_track.cpp`**: `TrackTriggeringJob`으로 `[from_ratio, to_ratio]` 구간의 모든 상승(`Rising`)·하강(`Falling`) 에지를 누락 없이 추출하고, `FloatTrackSamplingJob`으로 현재 시점 트랙 값·활성 히트 윈도우 상태를 질의.
- **`anim_graph.hpp` / `src/anim_graph.cpp` / `src/anim_graph_codec.cpp` / `schemas/yun.anim_graph.schema.json`**: 통합 `AnimGraphInstance` 및 JSON 코덱/스키마.

### 2.2 런타임·MCP 통합 (`engine/runtime/src/runtime_anim_graph.cpp`)
- `CharacterRuntime::Instance`에 선택적 `std::unique_ptr<anim::AnimGraphInstance> anim_graph`(기본 `nullptr`)를 두고, 연결된 캐릭터에만 `AnimGraphInstance::evaluate()` → 루트 모션 `Transform` 반영 → GPU 스키닝 팔레트 업로드를 실행한다.
- MCP 도구 4종: `anim_graph.attach`, `anim_graph.set`, `anim_graph.status`, `anim_graph.detach`.

## 3. 정량 측정 결과 (`windows-msvc-release`, `skyline_android` 59관절)

### 3.1 CPU 성능 및 정확도 (`yr_anim_tests` Release)

| 항목 | 실측 수치 | 비고 |
| :--- | :--- | :--- |
| AnimGraph 평가 비용 (1 / 8 / 32캐릭터 p50) | **`0.0147 ms` / `0.1163 ms` / `0.4844 ms`** | 1D 블렌드 스페이스 + 상체 마스크 + 노티파이 + 팔레트 (`p95`: `0.0189 / 0.1504 / 0.6618 ms`) |
| 이너셜라이제이션 (`walk` → `idle`, 0.25 s) | 스냅 `29.261°` → Quintic **`5.030°`** (**5.8배 감소**), Spring **`6.946°`**, 재중단 최대 **`7.353°`** | Release 평가 비용 Quintic **`12.24 µs`** vs Crossfade `12.57 µs` |
| 상·하체 본 마스크 분리 | 하체 발 오차 **`0.000000 m`**, 상체 손 변위 **`+0.2929 m`** | 순수 `walk` 대비 발 위치 완전 일치 |
| 모델 공간 IK (v0.17, Aim + Two-Bone 동시) | `foot_r` **`5.07 mm`**, `hand_r` **`4.58 mm`**, `head_aim` **`0.000°`** | `soften ∈ [0..1]`·도달 불가 목표 NaN **0건** |
| 루트 모션 (`MotionExtractor` + `MotionBlendingJob`) | `skyline_android` walk 1주기 **`1.2135 m`** (원본 `1.21348 m`), 블렌드 `0.6000 m`, 루프 경계 `0.6000 m` | 루프 경계·다중 루프 연속성 확인 |
| IFrame 탐색 (30초·901키·20관절 무작위 점프 400회) | 미사용 `21.37 µs` → `iframe_interval=0.5 s` **`2.29 µs`** (**9.31배 가속**) | 메모리 증가 `+1.7%` (`185,748 → 188,928 B`), 포즈 오차 **`0.0000000 m`** |
| 상승/하강 에지 노티파이 (`TrackTriggeringJob` + `TrackSamplingJob`) | **0 누락** (`12/12` 상승, `12/12` 하강, 5 ms 초단 펄스 포함) | 15/30/60/120 Hz, 0.5 s 히치, 3루프 점프(3.0 s), 무작위 지터(5~180 ms), 역재생 전 구간 검증 |

### 3.2 `perf_gate` (1080p, 3회 중앙값 — 병렬 GPU 부하 `bg 23~37%` 주의)

> [!WARNING]
> 측정 시점 동일 장비에서 병렬 G3 워커(`python.exe` TTS 및 `anhinga` 테스트)가 지속적으로 GPU `23~37%`·VRAM `5.2 GiB`를 점유해 `p99`/`p99_over_p50`에 외부 스파이크가 유입되었다. 원본 로그: [`results/perf_gate.txt`](results/perf_gate.txt).

| 장면 | 3회 중앙값 p50 (ms) | 3회 중앙값 p99 (ms) | Run 2 p50 / p99 (ms) | Heap p50 / p99 | 신규 PSO | Vulkan 오류 | 판정 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| `pathd_d12_player` | **11.47** | **20.52** | 11.33 / 18.12 | 2,574 / 2,913 | 0 | 0 | **PASS** |
| `pathd_d12_review_cam` | 15.69 | 28.32 | **10.43 / 15.51** | 2,574 / 3,101 | 0 | 0 | 경합 오염(`bg 27~28%`) |
| `ms1_coast_player` | **6.73** | 14.21 | **6.73 / 11.04** | 1,755 / 2,050 | 0 | 0 | `p99/p50` 경합 오염 |
| `ms1_canyon_player` | **3.56** | 14.60 | **2.88 / 6.92** | 1,665 / 1,774 | 0 | 0 | `p99/p50` 경합 오염 |
| `ms1_meadow_player` | **4.07** | 10.52 | **3.80 / 7.40** | 1,648 / 1,843 | 0 | 0 | `p99/p50` 경합 오염 |

- 모든 5개 장면에서 기기 비의존 불변량인 `pipelines_steady = 0`, `validation_errors = 0`, `heap_allocs_p50`(`2574/2574/1755/1665/1648`)이 기준선(`597f262`)과 정확히 일치하며, 기본 꺼짐 시 추가 CPU/GPU/할당 비용이 0임을 확인했다.

## 4. 시각 검증 캡처 (`shots/g3a_*.jpg`)

| 캡처 | 설명 |
| :--- | :--- |
| ![Inertialization Transition](shots/g3a_01_inertialization.jpg) | `Walk → Reach` 전환 +2프레임(33 ms): 좌(`Walk` 기준) · 중앙(**InertializeQuintic 0.25 s** 부드러운 중간 전환) · 우(**Hard Snap 0.0 s**) |
| ![Upper/Lower-Body Bone Mask](shots/g3a_02_bone_mask.jpg) | 상·하체 본 마스크 레이어링: 좌(전신 `Walk`) · 중앙(**Walk 하체 + Reach 상체**, 발 오차 `0.000000 m`) · 우(전신 `Reach`) |
| ![Two-Bone & Aim IK](shots/g3a_03_ik_twobone_aim.jpg) | 모델 공간 IK: 좌(IK 없음) · 중앙(**Two-Bone IK** 노랑=`foot_r`, 흰색=`hand_r`) · 우(**Aim IK 선행 + Two-Bone IK** 시안=`head_aim` `0.000°` 추적 중 손·발 목표 고정) |
| ![Root Motion & Edge Notifies](shots/g3a_04_notifies_root_motion.jpg) | 루트 모션(`MotionBlendingJob`) 전진 이동(`+0.39 m` / `+0.98 m`) + 상승/하강 에지 노티파이(`footstep_l/r`, `dust_step`, `reach_hit_window=ON`) |

## 5. 실행 및 사용 방법

```powershell
. .\scripts\vulkan_env.ps1
# 1. 단위·GPU 테스트 실행
.\build\windows-msvc-release\tests\unit\anim\yr_anim_tests.exe

# 2. 헤드리스 MCP 플레이어에서 AnimGraph 붙이고 제어하기
.\build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --mcp --scene samples/skyline42/skyline42_pose.yun.scene.json
```

MCP JSON-RPC 호출 예:
1. `anim_graph.attach` (`{"entity":"Pose0Deform","root_motion_enabled":true}`)
2. `anim_graph.set` (`{"entity":"Pose0Deform","state":"walk","transition_sec":0.25,"transition_mode":"quintic","upper_weight":0.8,"aim_ik":{"name":"head_aim","enabled":true,"target":[0.5,1.7,1.5],"weight":1.0}}`)
3. `sim.step` (`{"steps":30,"fixed_dt":0.0166667}`) → `anim_graph.status`로 루트 모션 누적 이동량, IK 도달 오차, 발소리·VFX·히트 윈도우 상승/하강 에지 노티파이 확인
4. `anim_graph.set` (`{"entity":"Pose0Deform","seek_time_s":0.35}`)로 IFrame 키 기반 결정론적 즉시 탐색
5. `anim_graph.detach`로 기본 `CharacterAnimator` 복귀
