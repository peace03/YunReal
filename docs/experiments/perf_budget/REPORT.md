# 경로 D 성능 예산 확보 (1단계)

경로 D 장면(D5, [`../prompt_to_scene/LOG_D6.md`](../prompt_to_scene/LOG_D6.md) 기준 1080p p50 16.41 ms, 한도 16.67 ms)에서 프레임 예산을 크게 확보한 기록이다. 목표는 1080p 중앙값 ≤12.0 ms(최소 합격선 ≤14.5 ms)였다. 결과 장면은 D7([`../prompt_to_scene/LOG_D7.md`](../prompt_to_scene/LOG_D7.md))이다.

## 결론

- **1080p p50 16.62 ms → 10.98 ms**(같은 세션, 번갈아 3회 중앙값, 플레이어 시점). review_cam은 16.66 → 10.95 ms다. 목표 ≤12.0 ms를 충족했다.
- 채택한 것:
  - 접근 B(LOD·임포스터): 먼 그림자 캐스케이드는 임포스터 캐스터만 그리고(`FoliageField.shadow_mesh_cascades`), 관목 3종은 14 m부터 임포스터로 그린다.
  - 접근 A(해상도): 그림자 맵을 장면별로 1024로 낮춘다(`DirectionalLight.shadow_resolution`).
- 되돌린 것: 접근 C(패스 비용 절감, 임포스터 그림자 셀 1개 샘플)는 효과가 미미해 킬했다([`IMPOSSIBLE.md`](IMPOSSIBLE.md)).
- 화질: FLIP 평균은 기준 캡처 대비 0.025(플레이어)·0.031(review_cam)이다. 기준 ≤0.05를 지켰다.
- 검증 오류는 0이다. 실사도는 13/14를 유지했다.
- 별도 수정: FoliageField 격자 예산이 경고 없이 밀도를 깎던 문제에 경고와 보고를 붙였다. 회귀 시험은 수정 전에 실패하는 것을 확인했다.

## 측정 방법

- **해상도·빌드**: 1920×1080, 릴리스 빌드. `render.profile_frame`의 300프레임 p50과 패스별 GPU ms(정확 프레임 5~9회 중앙값)를 쓴다.
- **도구**: [`../cheap_fake_rendering/tools/mcp_bench.py`](../cheap_fake_rendering/tools/mcp_bench.py)(이번에 패스별 삼각형 수 기록 추가). 설정은 [`steps/`](steps/)의 `bench_*.json`이고, 결과는 `out/`(git 제외)에 남는다.
- **반복**: 변형을 번갈아 띄우고 3회 중앙값을 쓴다. 스크리닝은 1회로 했다.
- **배경 GPU 부하**: 회차마다 `nvidia-smi`로 기록했다. 대부분 0%였고, 일부 회차는 4~21%였다(상주 프로그램은 입력 장치 에이전트 하나).
- **변형 만드는 법**
  - 장면 변형은 `scene.patch` 단계로 만든다([`tools/make_variant.py`](tools/make_variant.py)가 bench·캡처·비교 설정을 생성).
  - 셰이더·그래프 변형은 플레이어 작업 디렉터리를 바꿔 고친 셰이더 트리 복사본을 쓴다([`tools/make_proto_trees.ps1`](tools/make_proto_trees.ps1)). 플레이어는 `shaders/`를 작업 디렉터리에서 위로 찾기 때문이다.
- **FLIP**: `render.compare_golden`의 평균 FLIP이다. 기준은 D5 장면이다.
  - 바람·TAA 상태 때문에 같은 장면을 같은 세션에서 두 번 찍어도 FLIP이 0.085다([`steps/shots_ref.json`](steps/shots_ref.json)). 이 잡음이 기준 0.05보다 크다.
  - 그래서 바람을 끄고(`WindSettings.enabled false` 엔티티 추가) 캡처마다 새 플레이어를 띄워 48프레임째를 찍었다. 이렇게 하면 같은 장면끼리 FLIP 0(비트 동일)이다.
  - 따라서 이 FLIP은 렌더링 변경만의 차이이며, 바람 애니메이션 차이는 들어가지 않는다.
- 실행: [`tools/run_variant.ps1`](tools/run_variant.ps1) `-Name <변형>`.

## 1. 패스별 기준선 (main 9f030df, D5 장면)

플레이어 시점, 번갈아 3회 중앙값(`bench_pathd_d6.json`, 배경 5~15%). p50 16.52 ms, p95 19.14 ms, GPU 15.30 ms다.

| 패스 | GPU ms | 드로 | 비고 |
| --- | --- | --- | --- |
| **foliage_gbuffer** | **5.21** | 77 | 비용 1위 |
| **foliage_shadow_0~3** | **1.46 / 1.45 / 1.32 / 1.12 (합 5.35)** | 18×4 | 비용 2위(캐스케이드 4개 합) |
| **pbr_deferred_lighting** | **0.99** | 1 | 비용 3위 |
| terrain_gbuffer | 0.56 | 1 | |
| pbr_gbuffer | 0.35 | 50 | |
| pbr_gtao | 0.35 | 1 | |
| PostFx_TAA | 0.27 | 1 | |
| pbr_transparent_forward | 0.19 | 1 | |
| PostFx_TonemapAgX | 0.18 | 1 | |
| PostFx_CloudTrace | 0.15 | 1 | |
| csm_cascade_0~3(메시) | 0.07 / 0.10 / 0.12 / 0.12 | 50×4 | |
| 그 밖 (안개·구름·하늘·블룸·컬링 등) | 각 0.10 미만 | | |

### 비용 원인 진단 (스크리닝 1회)

| 시험 | 결과 | 해석 |
| --- | --- | --- |
| 식생 그림자 끔(`diag_split`) | p50 16.33 → 10.75 ms | 식생 그림자가 프레임의 1/3이다 |
| 그림자 셰이더 알파 테스트 제거(일회성 셰이더 탐침, 되돌림) | 그림자 합 5.3 → 약 2.7 ms(0.93 / 0.83 / 0.53 ms, 캐스케이드 0은 0.5 ms 미만) | 가까운 캐스케이드는 알파 테스트 카드의 겹침(필레이트), 먼 캐스케이드는 LOD1 메시 정점이 비용이다 |
| 960×540(`diag_540p`) | foliage_gbuffer 5.2 → 3.7 ms, 그림자 그대로 | foliage_gbuffer의 약 70%가 해상도와 무관하다(정점·삼각형 비용). 화면 해상도를 낮추거나 업스케일해도 크게 줄지 않는다 |
| 하층 식생 끔(`diag_split`) | foliage_gbuffer 5.2 → 2.05 ms | 하층(고사리·쐐기풀·관목)이 3.15 ms다 |
| 종별(`diag_species`) | 관목 1.82, 고사리 0.84, 원경 숲 임포스터 0.32, 쐐기풀 0.29, 어린 전나무 0.13 ms | 관목 메시(shrub02/04, 각 2.7만 삼각형)가 하층 비용의 대부분이다 |

- 캐스터 메시: 소나무 LOD1은 7.5만 삼각형, 전나무 LOD1은 4.2만~4.6만 삼각형이다.
- 해가 낮아(노을) 캐스케이드마다 빛 방향으로 긴 영역의 나무가 모두 캐스터가 된다.

## 2. 접근별 프로토타입 비교

각 접근을 기준(D5)에 단독으로 얹어 쟀다(`bench_cmp3.json`, 같은 세션, 번갈아 3회 중앙값, 배경 0~14%).

| 접근 | 변경 | p50 (ms) | 절감 | FLIP 평균 (플레이어 / review) | 판정 |
| --- | --- | --- | --- | --- | --- |
| 기준 | D5 | 16.47 | — | 0 / 0 | — |
| **B. LOD·임포스터 확대** | 먼 캐스케이드 임포스터 캐스터(`shadow_mesh_cascades 0`) + 하층 임포스터(관목 14 m, 고사리·쐐기풀 18 m) | **13.12** | **−3.35** | 0.029 / 0.037 | **채택(1순위)** |
| **A. 해상도** | 그림자 맵 2048 → 1024 | **13.45** | **−3.03** | 0.0003 증가(B 위에서 잰 값) | **채택(2순위)** |
| C. 패스 비용 절감 | 임포스터 그림자 캐스터가 셀 3개 대신 가장 무거운 셀 1개만 샘플 | 16.39 | −0.08(잡음 수준) | 0 / 0 | **킬**(미미) |

### B 세부 (`bench_smc.json`, 3회 중앙값, 같은 세션 기준 16.48 ms)

| `shadow_mesh_cascades` | p50 (ms) | 그림자 4패스 합 (ms) | FLIP (플레이어 / review) |
| --- | --- | --- | --- |
| 4(기존 동작) | 16.48 | 5.42 | 0 |
| 3 | — | — | 0.0017 / 0.0018 |
| 2 | 15.59 | 4.45 | 0.0076 / 0.0082 |
| 1 | 14.92 | 3.79 | 0.0085 / 0.0091 |
| **0** | **14.21** | **3.21** | **0.0092 / 0.0104** |

- 하층 임포스터(스크리닝 1회):
  - `uimp_a`(관목 10/14 m, 고사리·쐐기풀 14/18 m): foliage_gbuffer 5.39 → 3.83 ms, FLIP 0.021 / 0.028 → 통과
  - `uimp_b`(관목 6/8 m, 나머지 8/10 m): foliage_gbuffer 3.87 ms로 더 줄지 않았고 FLIP 0.120 / 0.105 → 미달, 킬
  - `under_imp15`/`25`: `impostor_distance_m`이 `lod1_distance_m`(30 m)보다 작으면 엔진이 30 m로 올린다. 두 변형이 같은 이미지라 효과가 작았고(−0.4 ms), 거리 설정을 고쳐 `uimp_a`로 다시 쟀다.
- 그림자 해상도 단계(`bench_sr.json`, `shadow_mesh_cascades 0` 위, 1회): 2048 14.19 / 1536 12.94 / 1024 11.93 ms. FLIP은 1536과 1024 모두 0.0093 / 0.0104로 `smc0`과 거의 같다. 노을 장면이라 직사광 그림자가 화면에서 차지하는 몫이 작기 때문이다. 그래서 1024를 골랐다.

### 누적 (효과 큰 순서 B → A → C)

| 단계 | p50 (ms) | 비고 |
| --- | --- | --- |
| 기준 D5 | 16.44 | `bench_final.json` 같은 세션 |
| B 전체 + A + C | 10.49 | FLIP 0.030 / 0.037 |
| **B(관목만 임포스터) + A + C** | **10.69** | FLIP 0.026 / 0.032. 고사리·쐐기풀 임포스터를 빼 0.2 ms를 주고 FLIP을 낮췄다 |
| 위에서 C만 뺌 (`bench_pc_on_top.json`) | GPU 9.70 vs 9.60 | C의 누적 이득은 그림자 패스 0.18 ms, GPU 0.1 ms 수준이다. 미미해서 킬 |

최종 채택은 **B(관목만) + A**다. 장면은 D7이다.

## 3. 최종 결과 (D7, `bench_pathd_d7.json`, D5와 번갈아 3회)

| 앵글 | D5 회차별 p50 | D5 중앙값 | **D7 회차별 p50** | **D7 중앙값** | D7 GPU |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 16.49 / 16.62 / 16.68 | 16.62 | 12.18 / 10.98 / 10.90 | **10.98** | 9.82 |
| review_cam | 16.66 / 16.69 / 16.66 | 16.66 | 10.95 / 10.94 / 10.97 | **10.95** | 9.85 |

- 배경 GPU 부하: 0~20%. D7 1회차 12.18 ms는 배경 0%에서도 나온 이상값이다.
- 벽시계(헌장 (c) 방식, `scene_d/tools/bench.ps1`, D5와 번갈아 3회):
  - D5: 18.36 / 17.01 / 16.91 ms(중앙값 17.01)
  - **D7: 11.16 / 11.14 / 10.92 ms(중앙값 11.14, 약 90 FPS)**
- D7 패스(플레이어 시점):
  - foliage_gbuffer 4.15 ms, deferred 1.02 ms
  - foliage_shadow_0~3: 0.24 / 0.24 / 0.27 / 0.19 ms(합 0.94 ms, 기준 5.35 ms)
- FLIP(D5 대비, 바람 끔): 0.0253 / 0.0311. 같은 빌드에서 D5를 다시 찍으면 기준 캡처와 FLIP 0이라, 기본값을 쓰는 장면은 이미지가 바뀌지 않는다.
- 검증: `VK_LOADER_DEBUG=layer`로 헤드리스 1080p 240프레임을 돌렸다. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스)가 있고, Validation/VUID 0줄, `validation_errors: 0`, `validation_layer_active: true`다.

## 4. 엔진 변경

### 4-1. `FoliageField.shadow_mesh_cascades` (접근 B)

- 범위는 0~4, 기본 4(기존 동작)다. 가까운 캐스케이드부터 이 수만큼만 LOD1 메시 캐스터를 그린다.
- 그 뒤 캐스케이드에서는 임포스터가 있는 종의 모든 캐스터를 그 종의 임포스터로 그린다. 거리 0부터 그리며 LOD 페이드도 없다.
- 구현
  - 컬링 셰이더(`foliage_cull.slang` `cs_cull_shadow`, `params.x`)가 리스트를 고른다.
  - CPU(`foliage_cull.cpp` `prepare_frame`)는 해당 캐스케이드의 메시 드로를 만들지 않는다.
  - 임포스터 드로는 `FoliageDrawRef.impostor_only`로 페이드인을 끈다(`foliage_pass.cpp`).
- 스키마·메타: `components.hpp`, `yun.scene.schema.json`.

### 4-2. `DirectionalLight.shadow_resolution` (접근 A)

- 범위: 0 또는 256~4096, 기본 0이다. 0이면 렌더러 기본값(런타임 2048)을 쓴다.
- 장면이 값을 정하면 그래프 JSON이 선언한 `shadow_cascades` 크기보다 우선한다.
  - `PbrPipeline::register_with_rdg`가 새 `RenderGraph::set_resource_extent`로 그 크기를 덮어쓴다.
  - 볼류메트릭 안개의 CSM 행렬 텍셀 스냅도 같은 해상도(`PbrPipeline::csm_resolution`)를 쓴다.
- 스키마·메타: flecs 멤버, `.d.ts`(`dts_generator.cpp`, `sdk/ts/yunreal.d.ts`), `yun.scene.schema.json`.

### 4-3. FoliageField 밀도 예산 경고·보고 (요청 (3))

- **문제**: 두 단계 모두 아무 말 없이 밀도를 깎았다.
  - `density_per_m2 × 면적`이 `4 × max_instances`를 넘는 종은 격자를 거칠게 만든다.
  - 그 뒤 모든 종을 함께 `max_instances`까지 균일하게 솎는다.
  - 장면 작성자는 스캐터가 요청보다 성기게 그려진다는 것을 알 수 없었다.
- **수정**
  - `scatter_foliage`가 종별 `ScatterResult.budget`(`requested`: 규칙을 통과한 요청 수, 거친 격자는 배율로 추정 / `kept`: 솎은 뒤 남은 수)을 낸다.
  - 런타임은 깎인 종마다 빌드당 한 번 경고한다. 예: `FoliageField species 0 (plant.gltf): density_per_m2 0.5 cut to 12% by max_instances 1000 (1000 of ~8192 scattered instances); raise max_instances or lower density_per_m2.`
  - `render.profile_frame`의 `foliage` 보고에 `density_cut_species`와 `min_density_kept`를 더했다.
- **회귀 시험**
  - `test_runtime_foliage.cpp` "density cut by max_instances is warned and reported"
  - `test_pbr_foliage_scatter.cpp` "reports the density max_instances cut per species"
- **수정 전 실패 확인**: 보고 필드 검사를 뺀 런타임 시험을 수정 전 엔진에서 돌렸다. 8192개를 요청했지만 1000개만 그렸고 경고는 0줄이었다. 경고 검사 3개가 실패했다(`0 == 1`).
- 경로 D 장면: `max_instances` 100만에 스캐터 28.6만 개라 깎이지 않는다. 경고도 없다.

### 회귀 시험

- `test_runtime_foliage.cpp` "impostor-only far cascades and a smaller shadow map keep the foliage shadow":
  - 낮은 해 아래 식물 밭에서 바닥 밝기를 잰다.
  - `shadow_mesh_cascades` 1·0과 `shadow_resolution` 1024에서도 그림자 어둡기가 기존(메시 캐스터, 2048)의 ±25% 안이어야 한다.
  - 그림자 드로 수는 8 → 5 → 4다. 검증 오류는 0이어야 한다.
- `test_rdg_vulkan.cpp` "set_resource_extent overrides a JSON-declared fixed size":
  - JSON의 2048이 1024로 바뀌고, 화면 크기 텍스처는 그대로여야 한다.
  - 0은 `InvalidArgument`, 없는 이름은 `NotFound`다.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 758/758 통과, 엔진 코드 경고 0.
- 수정 전 실패 확인: 두 필드와 API가 없어 시험이 컴파일되지 않는다. 수정 전 플레이어는 `shadow_resolution` 패치를 스키마 `unknown_key`로 거부했다(D7 장면 생성 첫 시도에서 확인).

## 5. 남은 문제

- **foliage_gbuffer 4.1 ms가 여전히 최대 패스다.** 해상도와 무관한 정점 비용이 대부분이다.
  - 근경 고사리·쐐기풀은 카드 겹침이 크다.
  - 원경 숲 임포스터는 3.7만 개다.
  - 후보: 하층 식생 LOD1(엔진 가져오기 `--card-count`·`--simplify`로 카드 수 축소), 임포스터 프레임 간 캐시.
- **그림자 해상도 1024는 장면별 선택이다.** 낮 장면이나 근접 그림자가 중요한 장면에서는 경계가 부드러워진다. 기본값(2048)은 바꾸지 않았다.
- **임포스터 캐스터만 쓰는 캐스케이드의 근접 나무 그림자**: 빛을 향한 빌보드 한 장의 실루엣이다. 노을 장면에서는 FLIP 0.01 수준이지만, 해가 높고 나무가 카메라 바로 옆에 있으면 차이가 커질 수 있다. 장면마다 1~2로 조절한다.
- **접근 C는 킬했다.** 해상도·업스케일 계열(화면 해상도 축소 + TAA 업스케일)은 540p 진단에서 foliage 비용이 해상도와 거의 무관해 프로토타입하지 않았다. 대신 그림자 맵 해상도를 접근 A로 썼다.

## 6. 2단계 D8: 반사·간접광 + 안개 마감의 비용

D7에서 확보한 예산(약 5.6 ms) 가운데 실사도 2단계(D7 13/14 → D8 14/14)에 쓴 몫이다. 화질·채점은 [`../prompt_to_scene/LOG_D8.md`](../prompt_to_scene/LOG_D8.md)에 있다.

- **가드레일**: 반사 증가 ≤0.5 ms, 안개 증가 ≤0.3 ms, 1080p ≤16.67 ms. 세 기준을 모두 지켰다.
- **측정**: [`steps/bench_pathd_d8.json`](steps/bench_pathd_d8.json), D7과 번갈아 3회, 300프레임 p50. 배경 GPU 0%, 매 회 `validation_errors` 0.

| 앵글 | D7 p50 중앙값 | **D8 p50 중앙값** | GPU D7 → D8 |
| --- | --- | --- | --- |
| 플레이어 시점 | 11.02 ms | **11.20 ms** | 9.85 → 10.02 ms |
| review_cam | 11.11 ms | **11.18 ms** | 9.96 → 10.11 ms |

| 기능 | 패스 | 증가(플레이어 / review_cam) | 가드레일 |
| --- | --- | --- | --- |
| 불투명 재질 반사 차폐 `ssr_sky_occlusion` | `pbr_deferred_lighting` | +0.025 / +0.044 ms | 반사 ≤0.5 |
| 수면 SSR 거리 `ssr_max_distance_m` | `pbr_water` | −0.001 / +0.002 ms | 반사 ≤0.5 |
| 하늘빛 안개 `fog_sky_ambient`(froxel당 SH 평가) | `PostFx_VolumetricFogInject` | +0.037 / +0.040 ms | 안개 ≤0.3 |
| 매끈한 froxel 복원 `fog_smooth_froxels`(탭 1 → 4) | `PostFx_VolumetricFogApply` | +0.042 / +0.044 ms | 안개 ≤0.3 |
| (국소 볼륨 5 → 10개) | `PostFx_VolumetricFogInject`에 포함 | 위에 포함 | |

- 반사 합 +0.02~0.05 ms, 안개 합 +0.08 ms다. GPU 증가 +0.15~0.17 ms의 나머지는 장면이 같은 패스(`foliage_gbuffer` 등)의 회차 간 흔들림이다.
- 반사 차폐가 싼 이유: 러프니스 0.85 미만이고 스페큘러 몫(`F·specular_ao` 휘도)이 0.04를 넘는 불투명 픽셀만 16단계 광선을 쏜다. 반투과 잎은 제외한다. 화면 대부분인 잎·거친 나무껍질은 건너뛴다.
- 안개가 싼 이유: froxel 볼륨(160×90×64)은 화면 해상도와 무관하다. SH 평가는 froxel마다 한 번(92만 회)이고, 적용 패스 탭 증가는 텍스처 캐시 안에서 끝난다.
- 벽시계 측정(`scene_d/tools/bench.ps1`)은 로딩 시간이 회차마다 25~35 s로 흔들려 이번 세션에서 판정에 쓰지 못했다(LOG_D8 "프레임 시간").
- 킬한 접근: froxel 위치를 프레임마다 흔들기([`IMPOSSIBLE.md`](IMPOSSIBLE.md) "2단계 D8").

## 7. 2.5단계 묶음1 D9: GPU 베지어 풀의 비용

D8 장면의 듬성듬성한 숲 바닥을 GPU 풀(`GrassField`)로 채운 비용이다. 화질·채점은 [`../prompt_to_scene/LOG_D9.md`](../prompt_to_scene/LOG_D9.md)에 있다.

- **가드레일**: 묶음 증가 +0.3~0.6 ms, 1080p p50 ≤16.67 ms(권장 ≤14.5).
- **측정**: [`steps/bench_pathd_d9.json`](steps/bench_pathd_d9.json), D8과 번갈아 3회, 300프레임 p50. 배경 GPU 0%, 매 회 `validation_errors` 0.

| 앵글 | D8 p50 중앙값 | **D9 p50 중앙값** | GPU D8 → D9 |
| --- | --- | --- | --- |
| 플레이어 시점 | 11.16 ms | **12.13 ms** | 10.00 → 11.12 ms |
| review_cam | 11.19 ms | **12.14 ms** | 10.11 → 11.04 ms |

| 패스 | 하는 일 | ms(플레이어 / review_cam) |
| --- | --- | --- |
| `grass_interaction` | 256² 인터랙션 RT 갱신(밀림 기록 + 지수 복원) | 0.007 / 0.007 |
| `grass_generate` | 격자 79만 칸 배치·솎기·컬링 → 근경 1.7만·원경 7.8만 가닥 + 간접 인자 | 0.152 / 0.152 |
| `grass_gbuffer` | 간접 드로 2개(근경 15정점·원경 7정점 가닥) | 0.327 / 0.310 |
| **풀 합** | | **0.486 / 0.468** |

- **바람 분해**([`steps/bench_d9_split.json`](steps/bench_d9_split.json), review_cam, 번갈아 2회): 바람·풀 모두 끔 11.20 ms, 풀만 11.73 ms(+0.53), 바람만 11.79 ms(+0.59), 둘 다 12.17 ms. 바람의 몫은 기존 식생 정점 셰이더(`foliage_gbuffer` 4.33 → 4.86 ms)다. 풀 비용은 바람과 무관하다.
- **판정**: 풀 묶음은 +0.47~0.53 ms로 예산 안이다. D9가 바람을 켠 것까지 넣으면 +0.95 ms라 예산 상한을 넘는다. 바람은 기존 기능의 비용이라 묶음 밖으로 보고 켠 채로 두었다(LOG_D9 "남은 문제" 1, 오너 판단 대상). 프레임 p50 12.14 ms는 권장 14.5 ms 안이다.
- 풀이 싼 이유:
  - 메시·텍스처 샘플이 없다. 가닥은 정점 셰이더가 베지어로 만들고, 픽셀 셰이더는 산술만 한다.
  - 알파 테스트가 없는 불투명이라 조기 깊이 테스트가 산다.
  - 원경은 남김 0.3으로 솎고 폭을 넓혀(최대 4배) 덮임을 유지하면서 정점 수를 줄인다.
  - 배치는 칸마다 스레드 하나이고, 빈 칸(거리·스플랫·패치·절두체)은 일찍 빠진다.
- 킬·보류: Shell Texturing(비교 후 킬), 풀 그림자 드리우기(보류). [`IMPOSSIBLE.md`](IMPOSSIBLE.md) "2.5단계 묶음1".

## 8. 2.5단계 묶음2 D10: 바위-지형 혼합 + POM/PDO + 젖음·웅덩이의 비용

D9 장면에 바위 지형 혼합(6개), 자갈길 시차 가림 + 픽셀 깊이 오프셋 + 높이 홈 웅덩이, 전역 젖음(`SurfaceWetness`)을 켠 비용이다. 화질·채점은 [`../prompt_to_scene/LOG_D10.md`](../prompt_to_scene/LOG_D10.md)에 있다.

- **가드레일**: 묶음 증가 +0.2~0.4 ms, 1080p p50 ≤16.67 ms(권장 ≤14.5).
- **측정**: [`steps/bench_pathd_d10.json`](steps/bench_pathd_d10.json), D9와 번갈아 3회, 300프레임 p50. 배경 GPU 0%, 매 회 `validation_errors` 0.

| 앵글 | D9 p50 중앙값 | **D10 p50 중앙값** | GPU D9 → D10 |
| --- | --- | --- | --- |
| 플레이어 시점 | 12.17 ms | **12.49 ms** | 11.01 → 11.28 ms |
| review_cam | 12.21 ms | **12.50 ms** | 10.98 → 11.31 ms |

| 패스 | 하는 일 | 증가 ms(플레이어 / review_cam) |
| --- | --- | --- |
| `pbr_gbuffer` | 확장 PSO(바위 지형 혼합: 지형 하이트맵·스플랫·레이어 2개 × Y/X/Z 투영, 자갈 POM 4~16걸음 + PDO), 모든 메시 젖음 | +0.199 / +0.164 |
| `terrain_gbuffer` | 젖음·웅덩이(하이트맵 오목 5탭 + 패치 노이즈 2옥타브, 웅덩이 픽셀만 파문) | +0.122 / +0.089 |
| **합** | | **+0.32 / +0.25** |

**기능별 분해**([`steps/bench_d10_split.json`](steps/bench_d10_split.json), review_cam, D10에서 기능 하나씩 끔, 번갈아 2회 중앙값, ms):

| 변형 | p50 | GPU | `pbr_gbuffer` | `terrain_gbuffer` | 그 기능의 몫(패스) |
| --- | --- | --- | --- | --- | --- |
| D10(전부 켬) | 12.47 | 11.28 | 0.518 | 0.726 | |
| 젖음 끔 | 12.33 | 11.16 | 0.516 | 0.612 | 젖음·웅덩이 **+0.11**(지형), 메시 +0.00 |
| 자갈 POM/PDO 끔(`gravel_d4`) | 12.39 | 11.25 | 0.445 | 0.729 | POM+PDO **+0.07** |
| 바위 지형 혼합 끔 | 12.38 | 11.25 | 0.443 | 0.755 | 지형 혼합 **+0.08** |
| 전부 끔(= D9) | 12.18 | 11.10 | 0.359 | 0.628 | 합 +0.26 |

- 세 기능의 패스 몫 합(0.11 + 0.07 + 0.08 = 0.26 ms)이 전부 끈 변형과의 차(0.16 + 0.10 = 0.26 ms)와 맞는다. p50은 2회 사이에 ±0.1 ms 흔들려 기능별 판정에는 패스 시간을 쓴다.

- **판정**: 묶음 증가 p50 +0.31 / +0.28 ms로 예산 안이다. 프레임 p50 12.50 ms는 권장 14.5 ms 안이다.
- 싼 이유:
  - 확장 셰이더는 확장 재질의 드로에만 쓴다(바위 6개 + 길 1개). 나머지 메시는 이전 PSO 그대로다.
  - 지형 혼합은 메시 위치의 지형 높이 위 띠(0.6 m) 밖에서 바로 돌아간다. 텍스처는 상위 2레이어만, 옆면 X/Z 투영은 옆면 가중치 0.05 넘을 때만 읽는다.
  - POM 걸음 수가 시선 각도에 따라 4(정면)~16이다. 높이 맵 한 장(R)만 읽는다.
  - 파문은 웅덩이 픽셀에서만, 고리가 2픽셀보다 작아지는 거리에서는 계산하지 않는다.
- 회귀: 새 빌드 D9 p50(12.17 / 12.21)은 D9 기록(12.13 / 12.14)과 0.04~0.07 ms 안이고, 기존 빌드와 캡처가 비트 동일하다(FLIP 0).
- 킬: 스캔 바위 POM/PDO, 웅덩이 전용 SSR 패스(보류). [`IMPOSSIBLE.md`](IMPOSSIBLE.md) "2.5단계 묶음2".

## 9. 2.5단계 묶음3 D11: 폭포 Flowmap + 물보라 + FFT 바다 포말 마감의 비용

D10 장면에 바위 노두 5개, `Waterfall`(2위상 Flowmap·중력 스트레치·Depth Fade 포말·포말 원판), 물보라 `VfxEffect`(기존 2D 유체 플립북)를 더한 비용이다. 화질·채점은 [`../prompt_to_scene/LOG_D11.md`](../prompt_to_scene/LOG_D11.md)에 있다.

- **가드레일**: 묶음 증가 +0.3~0.5 ms, 1080p p50 ≤16.67 ms(권장 ≤14.5).
- **측정**: [`steps/bench_pathd_d11.json`](steps/bench_pathd_d11.json), D10과 번갈아 3회, 300프레임 p50. 배경 GPU 0%, 매 회 `validation_errors` 0.

| 앵글 | D10 p50 중앙값 | **D11 p50 중앙값** | GPU D10 → D11 |
| --- | --- | --- | --- |
| 플레이어 시점 | 12.49 ms | **12.39 ms** | 11.22 → 11.17 ms |
| review_cam | 12.48 ms | **12.44 ms** | 11.31 → 11.19 ms |

- 출하 시점에서 폭포는 화면 밖이다. `pbr_waterfall`은 0.006 ms(2드로, 수동 깊이 시험에서 모두 버림)이고 나머지 패스 변화(±0.14 ms)는 흔들림이다. 출하 시점 비용은 0으로 본다.

**폭포 시점 분해**([`steps/bench_d11_split.json`](steps/bench_d11_split.json), 호수 위 폭포 정면 시점, D11에서 하나씩 끔, 번갈아 3회 중앙값, ms):

| 변형 | p50 | GPU | `pbr_waterfall` | `vfx_effects_draw` | 몫 |
| --- | --- | --- | --- | --- | --- |
| D11(전부 켬) | 10.07 | 9.18 | 0.038 | 0.064 | |
| 폭포 끔 | 10.02 | 9.14 | 0 | 0.064 | 폭포 +0.05 |
| 물보라 끔 | 9.99 | 8.91 | 0.038 | 0.010 | 물보라 +0.08 |
| 둘 다 끔 | 9.96 | 8.88 | 0 | 0.010 | **합 +0.11** |

- **FFT 바다**(별도 장면 `fft_ocean`, 수면이 화면 대부분인 최악 시점): 포말 지속 `foam_decay_s` p50 5.61 → 5.79 ms(**+0.18**, `pbr_water` +0.16), 바람 흰 물결은 상수 하나라 추가 비용 없음. [`../fft_ocean/REPORT.md`](../fft_ocean/REPORT.md) 7절.
- **판정**: 폭포 묶음 +0.11 ms, 바다 포말 지속 +0.18 ms로 둘 다 예산 +0.3~0.5 ms 아래다. 프레임 p50 12.39 ms는 권장 14.5 ms 안이다.
- 싼 이유:
  - 폭포는 정점 버퍼 없이 48줄 스토리지 버퍼로 시트 47×8칸 + 원판 1개를 그린다. 픽셀당 플립북 무늬 2위상 × 4옥타브 해시 노이즈, CSM 4탭이다.
  - PSO를 처음 그릴 때 만들어 폭포 없는 장면은 비용 0이다.
  - 물보라는 기존 VFX 경로(시뮬레이션 +0.001 ms)이고 비용 대부분은 큰 카드 겹침(그리기 +0.054 ms)이다.
- 회귀: 새 빌드 D10 캡처가 기존 빌드(26adab0)와 비트 동일하다(4개 시점 FLIP 0). 새 빌드 D10 p50(12.49 / 12.48)은 D10 기록(12.49 / 12.50)과 같다.
- 킬·보류: 바람 흰 물결 첫 계수(킬), 포말 지속 3캐스케이드 구현(줄임), 폭포 수면 반사·속도 버퍼(보류). [`IMPOSSIBLE.md`](IMPOSSIBLE.md) "2.5단계 묶음3".

## 10. 2.5단계 묶음4 D12: Pivot Painter 계층 바람 + 잎 역광 투과의 비용

D11 장면의 나무·관목 11종에 `pivot_wind`(로드 때 자동으로 구운 피벗으로 원소를 부착점 둘레로 회전)를, `PostProcessVolume`에 `foliage_transmission` 0.4(엽록소 색 투과 + 잎 뒤 하늘빛)를 켠 비용이다. 원경 바람 페이드(교차 페이드 앞에서 WPO 0)는 모든 종에 적용된다. 화질·채점은 [`../prompt_to_scene/LOG_D12.md`](../prompt_to_scene/LOG_D12.md)에 있다.

- **가드레일**: 1080p p50 ≤16.67 ms(권장 ≤14.5), 검증 오류 0, 실사도 14/14.
- **측정**: [`steps/bench_pathd_d12.json`](steps/bench_pathd_d12.json), D11과 번갈아 2회, 300프레임 p50. 배경 GPU 0%, 매 회 `validation_errors` 0.

| 앵글 | D11 p50 중앙값 | **D12 p50 중앙값** | GPU D11 → D12 | `foliage_gbuffer` |
| --- | --- | --- | --- | --- |
| 플레이어 시점 | 12.51 ms | **12.99 ms** | 11.19 → 11.78 ms | 4.81 → 5.29 ms |
| review_cam | 12.63 ms | **13.09 ms** | 11.28 → 11.76 ms | 4.91 → 5.38 ms |

**분해**([`steps/bench_d12_split.json`](steps/bench_d12_split.json), D12에서 하나씩 끔, 번갈아 2회 중앙값, 플레이어 / review_cam p50 ms):

| 변형 | p50 | 몫 |
| --- | --- | --- |
| D12(전부 켬) | 12.98 / 13.02 | |
| Pivot 바람 끔 | 12.53 / 12.46 | Pivot **+0.45 / +0.55**(`foliage_gbuffer` +0.42 / +0.58) |
| 잎 투과 끔 | 12.93 / 13.07 | 투과 **+0.05 / −0.05**(디퍼드 조명 +0.02 / +0.06, 잡음 수준) |

- **판정**: 묶음 +0.46~0.48 ms, 프레임 p50 12.99 / 13.09 ms로 권장 14.5 ms 안이다.
- 비용은 정점 단계다. 경로 D 나무 메시는 정점이 많고(pine_b 39만, fir 31~33만, LOD1 5~8만) 정점마다 원소 사슬을 최대 4단계 돈다. 첫 구현(이번·이전 프레임 위치를 따로, 원소를 u32 8번 읽음)은 +0.79 / +1.06 ms였다. 두 위치를 한 번의 순회로 계산하고 원소를 uint4 두 번에 읽게 바꿔 줄였다(이미지 비트 동일, [`IMPOSSIBLE.md`](IMPOSSIBLE.md)).
- 그림자 패스(`foliage_shadow_*`)는 변화가 없다. D7부터 먼 캐스케이드는 임포스터 캐스터다.
- 회귀: 새 빌드 D11 캡처가 기존 빌드(3b529c1)와 비트 동일하다(4개 시점, 바람 끔). 평행 이동 바람 경로는 셰이더 재구성 전후 비트 동일(바람 켬).
- 킬: 중경 SDF 알파 커버리지(가는 바늘잎에서 밉 커버리지 붕괴). [`IMPOSSIBLE.md`](IMPOSSIBLE.md) "2.5단계 묶음4".
