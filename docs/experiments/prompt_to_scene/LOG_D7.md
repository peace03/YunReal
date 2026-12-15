# 경로 D 성능 예산 확보 (D7): 먼 캐스케이드 임포스터 그림자 + 그림자 맵 1024 + 관목 임포스터

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D6.md`](LOG_D6.md)(13/14, MCP p50 16.41 ms). 실험 전체 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md), 킬한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md).

## 결론 (한 줄)

D5 장면에 엔진 기능 2개(`FoliageField.shadow_mesh_cascades`, `DirectionalLight.shadow_resolution`)와 관목 LOD 거리 조정을 더해 **1080p p50 16.62 → 10.98 ms**(목표 ≤12.0 ms 충족)로 줄였다. FLIP은 0.025 / 0.031(기준 ≤0.05)이고 실사도는 **13/14를 유지**했다.

## D5에서 바꾼 것

장면 [`forest_cabin_d7.yun.scene.json`](scene_d/forest_cabin_d7.yun.scene.json)은 [`scene_d/steps/scene_d7.json`](scene_d/steps/scene_d7.json)(MCP `scene.load` → `scene.patch` → `scene.save`)으로 D5에서 만들었다.

| 무엇 | D5 | D7 | 이유 |
| --- | --- | --- | --- |
| `FoliageField.shadow_mesh_cascades`(새 필드) | 4(기본) | 0 | 나무 그림자 캐스터를 모든 캐스케이드에서 임포스터로 그린다. 식생 그림자 4패스 5.35 → 약 3.2 ms |
| `DirectionalLight.shadow_resolution`(새 필드) | 0(=2048) | 1024 | 노을 장면이라 직사광 그림자 경계가 화면에서 차지하는 몫이 작다. 그림자 4패스 → 0.94 ms |
| 관목 3종(species 10~12) `lod1_distance_m` / `impostor_distance_m` | 30 / 30 | 10 / 14 | 관목 메시(각 2.7만 삼각형)가 하층 G-Buffer 비용의 대부분이었다 |

엔진 변경의 자세한 설명은 [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 4절, 아키텍처 문서는 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md)다.

## 기준 충족 여부 (D5 → D7)

| 기준 | D5 | **D7** | D7 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 기준선 측정 → 진단 → 접근 3개 프로토타입·비교 → 누적 → 엔진 기능·회귀 시험 → D7 최종 측정·검증·문서 |
| (b) 걸어 다님 | 충족(창 모드 WASD) | **충족(변경 없음)** | 이동·충돌·지형은 D5와 같다. 바뀐 것은 식생 그림자·LOD 표현뿐이라 창 모드 WASD는 다시 돌리지 않았다 |
| (c) 60 FPS 초과 | 충족(16.44 ms) | **충족(중앙값 11.14 ms, 약 90 FPS)** | 아래 "프레임 시간" |
| (d) 사실감 | 13/14 | **13/14, 사진 착각 아니오** | 아래 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D7 헤드리스 1080p 240프레임. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), Validation/VUID 0줄, `validation_errors: 0`, `validation_layer_active: true` |

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D5와 번갈아 3회, 설정 [`../perf_budget/steps/bench_pathd_d7.json`](../perf_budget/steps/bench_pathd_d7.json), 배경 GPU 0~20%):

| 앵글 | D5 회차별 p50 (ms) | D5 중앙값 | D7 회차별 p50 (ms) | **D7 중앙값** | D7 GPU |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 16.49 / 16.62 / 16.68 | 16.62 | 12.18 / 10.98 / 10.90 | **10.98** | 9.82 |
| review_cam | 16.66 / 16.69 / 16.66 | 16.66 | 10.95 / 10.94 / 10.97 | **10.95** | 9.85 |

- D7 플레이어 1회차 12.18 ms는 배경 0%에서도 나온 이상값이다.
- D7 패스(플레이어 시점): foliage_gbuffer 4.15 ms(D5 5.21), foliage_shadow_0~3 0.24 / 0.24 / 0.27 / 0.19 ms(합 0.94, D5 5.35), deferred 1.02 ms.

**벽시계 측정**(헌장 (c) 방식, `scene_d/tools/bench.ps1`, 960−60프레임 ÷ 900, D5와 번갈아 3회):

| 장면 | 회차별 (ms) | 중앙값 |
| --- | --- | --- |
| D5 | 18.36 / 17.01 / 16.91 | 17.01 |
| **D7** | 11.16 / 11.14 / 10.92 | **11.14** |

## 화질 (FLIP, D5 기준 캡처 대비)

- 바람을 끄고(`WindSettings.enabled false` 엔티티 추가) 캡처마다 새 플레이어를 띄워 48프레임째를 찍었다. 같은 장면끼리 FLIP 0(비트 동일)이 되는 조건이다. 바람을 켠 같은 장면 두 장은 FLIP 0.085라 기준 0.05로 가를 수 없다.
- **D7: 플레이어 시점 0.0253, review_cam 0.0311**(설정 [`../perf_budget/steps/cap_d7.json`](../perf_budget/steps/cap_d7.json), [`cmp_d7.json`](../perf_budget/steps/cmp_d7.json)). 기준 ≤0.05를 지켰다.
- 이번 빌드로 D5를 다시 찍으면 기준 캡처와 FLIP 0이다. 새 필드의 기본값은 기존 화면을 바꾸지 않는다.

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

비교 이미지(왼쪽 D5, 오른쪽 D7, 바람 끔):

- review_cam: [`d7_review_cam_compare.jpg`](shots/d7_review_cam_compare.jpg)
- 플레이어 시점: [`d7_player_compare.jpg`](shots/d7_player_compare.jpg)
- 하층 확대(관목 임포스터 구간): [`d7_understory_crop.jpg`](shots/d7_understory_crop.jpg)

| 항목 | D5 | **D7** | D7 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 배치·카메라가 같다. 나무 실루엣은 G-Buffer 패스에서 그대로이고 그림자 캐스터만 임포스터다 |
| 2. 재질 디테일 | 2 | 2 | 오두막·바닥 재질이 같다 |
| 3. 식생 | 2 | 2 | 14 m 밖 관목이 임포스터라 잎 사이 틈이 조금 부드러워졌다. 확대 비교에서만 보이고 리뷰 앵글에서는 구분되지 않는다 |
| 4. 조명 | 2 | 2 | 노을 역광, 긴 나무 그림자가 유지된다. 그림자 맵 1024는 그림자 경계를 약간 부드럽게 하지만 노을의 넓은 반그늘 속이라 눈에 띄지 않는다 |
| 5. 대기 | 1 | 1 | D5와 같다(산기슭 계곡 안개 띠 없음) |
| 6. 접지 | 2 | 2 | 하층 접지 그림자는 캐스케이드 0의 임포스터 캐스터로 유지된다 |
| 7. 무결함 | 2 | 2 | 임포스터 전환 거리(14 m)에서 비교 이미지상 튐·구멍이 보이지 않는다. 바람 켠 상태의 전환 깜박임은 따로 확인하지 않았다 |
| **합계** | **13** | **13** | 점수 변화 없음. "사진으로 착각할 만한가"는 D5와 같은 이유로 **아니오** |

## 회귀 시험

- `test_runtime_foliage.cpp`
  - "impostor-only far cascades and a smaller shadow map keep the foliage shadow": `shadow_mesh_cascades` 1·0과 `shadow_resolution` 1024에서도 그림자 어둡기가 기존의 ±25% 안, 그림자 드로 8 → 5 → 4, 검증 오류 0.
  - "a FoliageField density cut by max_instances is warned and reported": 아래 "밀도 예산 경고".
- `test_pbr_foliage_scatter.cpp` "reports the density max_instances cut per species".
- `test_rdg_vulkan.cpp` "set_resource_extent overrides a JSON-declared fixed size".
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 758/758 통과.

## 밀도 예산 경고 (요청 (3))

- `FoliageField`가 `max_instances`를 넘는 밀도를 말없이 깎던 문제에 경고와 보고를 붙였다. 깎인 종마다 빌드당 한 번 `log_warn`을 내고, `render.profile_frame`의 `foliage` 보고에 `density_cut_species`·`min_density_kept`를 더했다.
- 수정 전 엔진에서 같은 시험을 돌려 경고 검사 3개가 실패하는 것을 확인했다(`0 == 1`).
- 경로 D 장면은 `max_instances` 100만에 스캐터 28.6만 개라 깎이지 않고 경고도 없다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 받기·B 카드 생성·가져오기는 docs/experiments/cheap_fake_rendering/tools/prepare_path_d.ps1 와 LOG_D4 "파이프라인" 순서
. .\scripts\vulkan_env.ps1
# D7 장면 생성(MCP 단계: D5 로드 → scene.patch → 저장)
$D = "docs/experiments/prompt_to_scene/scene_d"
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d7.json" --scene "$D/forest_cabin_d5.yun.scene.json" --log "$D/out/scene_d7_stderr.log"
# MCP 측정(D5와 번갈아 3회)
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d7.json --runs 3
# 벽시계 측정
powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/bench.ps1 -Runs 3 -Scene forest_cabin_d7.yun.scene.json
# FLIP(바람 끔, 새 프로세스 캡처 → 비교)
powershell -ExecutionPolicy Bypass -File docs/experiments/perf_budget/tools/run_variant.ps1 -Name d7 -NoBench
```

## 사람이 손댄 지점

- **0건**. 기준선 측정, 진단, 접근 설계·프로토타입·채택 판단, 엔진 기능·회귀 시험, 장면 패치, 측정을 모두 에이전트가 했다.
- (d) 채점은 에이전트 자기 채점이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. D7 장면은 MCP `scene.patch`로 만들었다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 변형별 bench·캡처·비교 설정 JSON | [`../perf_budget/tools/make_variant.py`](../perf_budget/tools/make_variant.py)(패치 → 단계 JSON) | MCP 단계 목록을 쓰는 엔진 편집 도구가 없음. 장면 데이터는 만들지 않음 | 편집 |
| 셰이더·그래프 프로토타입 트리 | [`../perf_budget/tools/make_proto_trees.ps1`](../perf_budget/tools/make_proto_trees.ps1)(셰이더 트리 복사 + 패치, `out/`에만) | 재빌드 없이 셰이더·그래프 JSON 변형을 재려고 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`(패스별 삼각형 수 기록 추가), `scene_d/tools/bench.ps1` | 측정 전용 | 측정 |
| 문서용 이미지 | [`../perf_budget/tools/make_shots_d7.py`](../perf_budget/tools/make_shots_d7.py)(PIL, 캡처 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 에셋 원본 | `tools/fetch_assets.ps1`, `prepare_path_d.ps1`(기존, 수정 없음) | D5와 같은 에셋 준비 | 전송 |

## 남은 문제

1. **foliage_gbuffer 4.15 ms가 최대 패스다.** 해상도와 거의 무관한 정점 비용이다(540p에서 30%만 줄었다). 후보: 하층 고사리·쐐기풀 LOD1 카드 축소(`asset.import`의 카드 수·간소화), 원경 숲 임포스터 3.7만 개의 프레임 간 캐시.
2. **그림자 맵 1024는 장면별 선택이다.** 낮 장면이나 근접 그림자가 중요한 장면에서는 경계가 부드러워진다. 기본값 2048은 그대로다.
3. **임포스터만 쓰는 캐스케이드의 근접 나무 그림자**는 빛을 향한 빌보드 한 장의 실루엣이다. 노을 장면에서는 FLIP 0.01 수준이지만, 해가 높고 나무가 카메라 옆에 있으면 차이가 커질 수 있다. 그런 장면은 `shadow_mesh_cascades`를 1~2로 둔다.
4. **D5에서 넘어온 실사도 한계**(계곡 안개 띠, 지붕 흰 반사 등)는 이번 범위 밖이다. 확보한 예산(약 5.6 ms)을 다음 실사도 작업에 쓸 수 있다.
