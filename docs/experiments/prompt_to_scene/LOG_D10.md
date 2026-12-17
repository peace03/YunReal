# 경로 D 2.5단계 묶음2 (D10): 바위-지형 Height-Lerp 혼합 + POM/PDO + 웅덩이·젖음 PBR

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D9.md`](LOG_D9.md)(14/14, MCP p50 12.13 ms). 비용 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 8절, 킬·보류한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md)("2.5단계 묶음2").

## 결론 (한 줄)

메시 G-Buffer에 확장 셰이더를 넣었다. 지형에 놓인 바위 밑동에 지형 레이어를 Height-Lerp로 입히고(지형 혼합), 높이 맵이 있는 재질은 시차 가림(POM)과 픽셀 깊이 오프셋(PDO)으로 깊이를 낸다. 장면 전역 `SurfaceWetness`가 지형과 메시에 다공성 암화, 높이 홈 웅덩이(노멀 평탄화 + 러프니스 0.05), 다중 위상 빗방울 파문을 준다. D10은 D9에 바위 6개 지형 혼합, 자갈길 POM+PDO+웅덩이, 비 그친 뒤의 젖음(웅덩이 30%, 비 0)을 켠 장면이다.

- 묶음 증가(p50): **+0.31 / +0.28 ms**(예산 +0.2~0.4 ms 충족). 패스 합 `pbr_gbuffer` +0.20 / +0.16, `terrain_gbuffer` +0.12 / +0.09 ms
- 1080p p50: **12.49 / 12.50 ms**(기준 ≤16.67, 권장 ≤14.5)
- 검증 오류 0, D9 회귀 FLIP 0(기존 빌드와 비트 동일), 실사도 14/14 유지
- 기존 시험: Debug 전체 771/771 통과(아래 "회귀 시험")
- 효과는 지면 진단 시점(식생을 걷어 낸 시점)에서 뚜렷하다. 출하 시점 4개에서는 고사리·풀이 바위 밑동과 길을 거의 가려 FLIP 0.013~0.023으로 작다.

(두 값은 플레이어 시점 / review_cam.)

## 목표와 가드레일 (요청 그대로)

| 가드레일 | 기준 | **D10** | 판정 |
| --- | --- | --- | --- |
| 묶음 예산 | +0.2~0.4 ms | p50 **+0.31 / +0.28 ms**, GPU +0.26 / +0.33 ms | 충족 |
| 1080p 프레임 | p50 ≤16.67 ms(권장 ≤14.5) | **12.49 / 12.50 ms**(D9 같은 세션 12.17 / 12.21) | 충족(여유 4.2 ms) |
| 검증 오류 0 | | 매 회 `validation_errors: 0`, 레이어 로드 확인(아래 (e)) | 충족 |
| 실사도 | 14/14 하락 금지 | **14/14** | 충족 |
| 기존 시험 | 통과 | Debug 전체 **771/771**, 엔진 경고 0 | 충족 |
| 회귀 FLIP | 새 기능을 켜지 않은 장면은 그대로 | 새 빌드 D9 vs 기존 빌드(65b8c15) D9: **0**(6개 시점 모두 FLIP 0, SSIM 1) | 충족 |

## 기법별 판정

| 요청 기법 | 결과 | 근거 |
| --- | --- | --- |
| 지형 텍스처 샘플 + Height-Lerp로 흙이 바위 틈으로 스밈 | **채택** | 바위 밑동 0.6 m 띠에 지형 상위 2레이어를 입히고, 경계를 지형 레이어 미세 높이 대 메시 AO로 가른다. [`d10_rock_blend_crop.jpg`](shots/d10_rock_blend_crop.jpg) |
| POM(자갈·바위 깊이) | **자갈길 채택, 스캔 바위 킬** | 자갈 변위 맵으로 3 cm 깊이. 낮은 시점에서 알갱이가 솟는다([`d10_path_compare.jpg`](shots/d10_path_compare.jpg)). 스캔 바위는 형상이 이미 실루엣이고 높이 맵이 없다(IMPOSSIBLE) |
| PDO(실루엣·교차선 보강) | **자갈길 채택** | 시차 깊이를 깊이 버퍼에 써서 길이 지형·풀과 만나는 선이 알갱이 높이로 맞물린다. 정지 캡처에서 눈에 띄는 차이는 작다(아래 "남은 문제" 3) |
| 급경사 Triplanar / 넓은 지면 Stochastic Tiling | **이미 있음(변경 없음)** | 지형 절벽 레이어 삼면 투영(`cliff_layer`·`steep_detail_tiling_m`)과 노이즈 오프셋 안티 타일링(`anti_tiling`)이 D3부터 켜져 있다. 바위 지형 혼합도 같은 안티 타일링 오프셋을 쓴다 |
| 다공성 암화 + 러프니스 0.05~0.1 | **채택** | `wetness` 0.35. 거친 비금속일수록 어둡고 채도가 오른다. 물막·웅덩이 러프니스 0.05 |
| 높이맵 홈 웅덩이(노멀 평탄화 + SSR/프로브 반사) | **채택** | 지형: 하이트맵 오목함 + 패치 노이즈. 자갈: 높이 맵 홈. 반사는 기존 디퍼드 IBL + 화면 공간 하늘 차폐(`ssr_sky_occlusion`)다. [`d10_rock_puddle_compare.jpg`](shots/d10_rock_puddle_compare.jpg) |
| 다중 위상 빗방울 파문 노멀 | **채택(D10 기본은 비 0)** | 칸 격자 3겹, 무작위 위상. 비 변형 캡처: [`d10_rain_ripples_crop.jpg`](shots/d10_rain_ripples_crop.jpg). D10 장면은 시안이 맑은 해 질 녘이라 비를 끄고 "비 그친 뒤"로 두었다 |

## 엔진 변경

자세한 설명은 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md) 2절 "Material"의 "높이 맵·시차·지형 혼합"과 "비 젖음·웅덩이 (`SurfaceWetness`)"에 있다.

1. **메시 확장 G-Buffer**(`shaders/pbr/gbuffer.slang`, 새 `gbuffer_surface.slang`·`gbuffer_ext_entry.slang`)
   - `shade_gbuffer<EXT>` 템플릿. 기존 진입점(`fs_main`, `fs_main_legacy`)은 EXT 0이라 생성 코드가 이전과 같다. 확장 진입점 4개(`fs_main_ext`·`_legacy`, `fs_main_ext_pdo`·`_legacy`)와 PSO 4개를 더했다.
   - 재질이 확장 기능을 하나라도 쓸 때만(`PbrMaterialData::needs_surface_ext()`) 드로마다 확장 PSO로 바꾼다. PDO는 `SV_Depth`를 쓰므로 별도 PSO다.
   - 지형 혼합은 지형 하이트맵(쌍선형), 스플랫, 레이어 배열 3종, 매크로를 메시 패스에 묶는다(바인딩 12~19). 지형이 없으면 흰·검정 폴백으로 꺼진다.
2. **재질**(`PbrMaterialData`, `.yun.mat.json`, `schemas/yun.mat.schema.json`, MCP `material.write`): `height` 텍스처 슬롯, `parallax_depth_m`·`parallax_steps`·`pixel_depth_offset`·`height_puddles`·`terrain_blend_height_m`·`terrain_blend_depth`·`terrain_blend_normal`·`terrain_blend_up_bias`.
3. **`SurfaceWetness` 컴포넌트**: 스키마(`yun.scene.schema.json`), flecs 멤버, 장면 코덱·inspect 필터 `surfacewetness`, 스트리밍 셀 제외 목록. 런타임 `update_wetness_render()` → `PbrPipeline::set_surface_wetness`.
4. **젖음 셰이더**(`shaders/pbr/surface_wetness.slang`): 지형(`terrain_gbuffer.slang`)과 메시가 같은 함수를 쓴다. 지형은 레이어 미세 높이(`TerrainSurface.micro`)를 웅덩이 채움에 더한다.
5. **정리**: 지형 안티 타일링 함수를 `terrain_antitiling.slang`으로 뺐다(지형·메시 혼합 공용, 동작 같음).

## 장면 변경 (D9 → D10)

장면 [`forest_cabin_d10.yun.scene.json`](scene_d/forest_cabin_d10.yun.scene.json)은 [`scene_d/steps/scene_d10.json`](scene_d/steps/scene_d10.json)(MCP `scene.load` → `material.write` 2개 → `scene.patch` → `scene.save`)으로 D9에서 만들었다.

| 무엇 | D9 | D10 | 이유 |
| --- | --- | --- | --- |
| 바위 6개(`rock2_a`·`rock2_b`·`rock_a`~`rock_d`) 재질 | glb 내장 | 내장 + `materials/rock_blend_d10.yun.mat.json`(스칼라만): 혼합 띠 0.6 m, 깊이 0.12, 노멀 0.6, 위쪽 0.6 | 스캔 바위 밑동의 다른 색 흙과 지형 사이 이음새 |
| 자갈길 재질 | `gravel_d4` | `gravel_d10` = `gravel_d4` + `height`(`gravel_disp_2k.jpg`), 시차 3 cm·16걸음, PDO, 웅덩이 | 평평한 자갈 사진 |
| 엔티티 `rain_wetness`(`SurfaceWetness`) | 없음 | 젖음 0.35, 웅덩이 0.3(패치 5 m, 오목 반경 2 m·깊이 6 cm), 웅덩이 러프니스 0.05, 최소 normal.y 0.95, 비 0 | 비 그친 숲 바닥 |

튜닝은 식생(`FoliageField`·`GrassField`)을 걷어 낸 지면 시점에서 했다(임시 단계 파일, 커밋 안 함).

| 시도 | 바꾼 것 | 판단 |
| --- | --- | --- |
| 첫 값 | 띠 0.35 m, 지면 몫 = (1 − 높이/띠) × 위쪽 보정, 높이 0~1 그대로 | 옆면에서 지면 몫이 0.5를 넘지 못해 밑동 수 cm만 바뀜. 띠 1.5 m로 키워도 같음(메시 AO≈1이 늘 이김) |
| t2(채택) | 지면 몫 = 1 − 높이/띠 + 위쪽 보정 × normal.y / 2, 두 높이를 0.5 중심으로 | 띠 중간에서 반반. 띠 0.6 m면 옆면 약 30 cm까지 흙이 스밈 |
| 웅덩이 첫 값 | 채움 = 0.45 오목 + 0.55 노이즈 − …, 수위 = 1 − 덮임 | 오목하지 않은 평지는 채움 최대 0.43이라 덮임 0.5에도 지형 웅덩이 0. 덮임 1도 평지 전부가 아님(GPU 시험으로 발견) |
| t2(채택) | 채움 = 노이즈 + 0.6 오목 + 0.2(0.5 − 미세 높이), 수위 = lerp(1, −0.06, 덮임) | 덮임 ≈ 평지 중 물 비율. 덮임 1 = 평지 전부 |

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D9와 번갈아 3회, 설정 [`../perf_budget/steps/bench_pathd_d10.json`](../perf_budget/steps/bench_pathd_d10.json), 배경 GPU 0%, 매 회 `validation_errors` 0):

| 앵글 | D9 회차별 p50 (ms) | D9 중앙값 | D10 회차별 p50 (ms) | **D10 중앙값** | GPU D9 → D10 |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 12.17 / 12.21 / 12.17 | 12.17 | 12.49 / 12.53 / 12.48 | **12.49** | 11.01 → 11.28 |
| review_cam | 12.20 / 12.25 / 12.21 | 12.21 | 12.50 / 12.50 / 12.47 | **12.50** | 10.98 → 11.31 |

패스별(3회 중앙값, ms, 플레이어 / review_cam):

| 패스 | D9 | D10 | 증가 |
| --- | --- | --- | --- |
| `pbr_gbuffer`(메시) | 0.361 / 0.357 | 0.560 / 0.522 | **+0.199 / +0.164** |
| `terrain_gbuffer` | 0.612 / 0.616 | 0.734 / 0.705 | **+0.122 / +0.089** |
| 그 밖 | | | 각 ±0.03(회차 흔들림) |

**기능별 분해**([`../perf_budget/steps/bench_d10_split.json`](../perf_budget/steps/bench_d10_split.json), review_cam, D10에서 기능 하나씩 끔, 번갈아 2회 중앙값, ms):

| 변형 | p50 | GPU | `pbr_gbuffer` | `terrain_gbuffer` | 그 기능의 몫(패스) |
| --- | --- | --- | --- | --- | --- |
| D10(전부 켬) | 12.47 | 11.28 | 0.518 | 0.726 | |
| 젖음 끔 | 12.33 | 11.16 | 0.516 | 0.612 | 젖음·웅덩이 **+0.11**(지형), 메시 +0.00 |
| 자갈 POM/PDO 끔(`gravel_d4`) | 12.39 | 11.25 | 0.445 | 0.729 | POM+PDO **+0.07** |
| 바위 지형 혼합 끔 | 12.38 | 11.25 | 0.443 | 0.755 | 지형 혼합 **+0.08** |
| 전부 끔(= D9) | 12.18 | 11.10 | 0.359 | 0.628 | 합 +0.26 |

- 세 기능의 패스 몫 합(0.11 + 0.07 + 0.08 = 0.26 ms)이 전부 끈 변형과의 차(0.16 + 0.10 = 0.26 ms)와 맞는다. p50은 2회 사이에 ±0.1 ms 흔들려 기능별 판정에는 패스 시간을 쓴다.

- D9 p50(12.17 / 12.21 ms)은 D9 기록(12.13 / 12.14 ms)과 0.04~0.07 ms 안이다. 새 빌드가 D9 장면을 느리게 하지 않았다(확장 PSO는 확장 재질에만 쓰인다).

## 화질 (FLIP)

- 캡처 조건은 D9와 같다. 바람을 끄고, 시점마다 새 플레이어를 띄워 48프레임째를 찍었다(1920×1080). 비교 단계: [`../perf_budget/steps/cmp_d10.json`](../perf_budget/steps/cmp_d10.json).
- **회귀**: 새 빌드로 찍은 D9와 기존 빌드(65b8c15, 임시 작업 트리 릴리스 빌드)의 D9는 review_cam·플레이어·호수·오두막·지면 진단 2개(바위, 자갈길) 모두 FLIP 0, SSIM 1, PSNR 100이다. 확장 기능을 쓰지 않는 장면은 비트 단위로 같다.
- **D10 vs D9**(의도한 변화)

| 시점 | FLIP 평균 | SSIM | 바뀐 곳 |
| --- | --- | --- | --- |
| review_cam | 0.017 | 0.997 | 오두막 벽·먼 산(젖음 암화), 식생 틈의 바위 |
| 플레이어 시점 | 0.016 | 0.997 | 같음 |
| 호수 | 0.013 | 0.998 | 물가 지면 |
| 오두막 | 0.023 | 0.997 | 오두막 벽·데크 |
| 지면 진단: 바위 밑동(`rocks_e`) | 0.105 | 0.891 | 바위 밑동 흙, 지면 젖음 |
| 지면 진단: 바위·통나무(`rock`) | 0.135 | 0.933 | 바위 옆 웅덩이(하늘 반사) |
| 지면 진단: 자갈길(`pathlow`) | 0.211 | 0.616 | 자갈 시차 깊이, 젖음 |

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

비교 이미지(왼쪽 D9, 오른쪽 D10, 바람 끔):

- review_cam: [`d10_review_cam_compare.jpg`](shots/d10_review_cam_compare.jpg)
- 플레이어 시점: [`d10_player_compare.jpg`](shots/d10_player_compare.jpg)
- 호수: [`d10_lake_compare.jpg`](shots/d10_lake_compare.jpg)
- 오두막: [`d10_cabin_compare.jpg`](shots/d10_cabin_compare.jpg)
- 지면 진단(식생 걷어 냄): 바위 밑동 [`d10_rock_blend_crop.jpg`](shots/d10_rock_blend_crop.jpg), 바위 옆 웅덩이 [`d10_rock_puddle_compare.jpg`](shots/d10_rock_puddle_compare.jpg), 자갈길 D9 | D10 | 비 변형 [`d10_path_compare.jpg`](shots/d10_path_compare.jpg), 자갈길 원본 [`d10_path_pom_1080p.jpg`](shots/d10_path_pom_1080p.jpg), 빗방울 파문 [`d10_rain_ripples_crop.jpg`](shots/d10_rain_ripples_crop.jpg)
- D10 리뷰 앵글 원본: [`d10_final_close_1080p.jpg`](shots/d10_final_close_1080p.jpg)

| 항목 | D9 | **D10** | D10 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 같다 |
| 2. 재질 디테일 | 2 | 2 | 자갈길 알갱이가 낮은 시점에서 솟는다(POM). 오두막 벽·바위가 젖어 조금 어둡다. 출하 시점에서는 길 대부분이 식생에 가려 차이가 작다 |
| 3. 식생 | 2 | 2 | 같다(식생 패스는 젖음을 받지 않음) |
| 4. 조명 | 2 | 2 | 같다. 웅덩이는 IBL·하늘 차폐 반사로 주변 지면과 같은 하늘을 비춘다 |
| 5. 대기 | 2 | 2 | 같다 |
| 6. 접지 | 2 | 2 | 바위 밑동이 지형 흙으로 이어진다(진단 시점). 출하 시점에서는 고사리·풀이 밑동을 가려 이미 2점이던 항목이 그대로다 |
| 7. 무결함 | 2 | 2 | 1080p 캡처에서 POM 계단·PDO 깊이 싸움·웅덩이 경계 계단은 보이지 않는다. 시간 깜박임은 정지 캡처로 확인하지 못했다 |
| **합계** | **14** | **14** | |

**"사진으로 착각할 만한가": 아니오.** 이번 묶음은 지면 근경의 재질을 다듬지만, 출하 시점에서는 식생이 지면을 거의 덮는다. 헌장 (d)는 여전히 미충족으로 적는다.

## 기준 충족 여부 (D9 → D10)

| 기준 | D9 | **D10** | D10 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건 |
| (b) 걸어 다님 | 충족(변경 없음) | **충족(변경 없음)** | 이동·충돌·지형 그대로. 젖음·혼합은 시각 요소다 |
| (c) 60 FPS 초과 | 충족(12.13 ms) | **충족(MCP p50 12.49 ms, 약 80 FPS)** | 위 "프레임 시간" |
| (d) 사실감 | 14/14 | **14/14, 사진 착각 아니오** | 위 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D10 헤드리스 1080p 240 + 30프레임. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), VUID 0줄, `validation_errors: 0` |

## 회귀 시험

- `tests/unit/pbr/test_pbr_surface_wet.cpp`(새 파일, GPU, 평지 128 m 지형)
  - 젖음: 끄면 기본과 알베도·러프니스·노멀이 비트 동일. 젖음 1이면 빨간 거친 지형이 0.75배 아래로 어두워지고 러프니스가 0.16 아래로 내려간다. 덮임 1이면 평지 전부 러프니스 0.05·노멀 위. 비: 같은 시각은 같은 노멀, 0.37 s 뒤는 다른 노멀, 기운 픽셀 50개 이상, 모든 노멀 유한.
  - 지형 혼합: 파란 2 m 상자가 빨간 지형 위에 있을 때 접점 15 cm 위는 빨강(지형), 1.5 m 위는 혼합 없는 프레임과 같은 파랑.
  - POM/PDO: 줄무늬 높이 맵 판을 비스듬히 볼 때 POM은 알베도를 바꾸고 래스터 깊이는 그대로다. PDO는 알베도가 POM과 같고, 덮인 픽셀의 1/4 넘게 깊이가 더 깊으며, 앞으로 나온 픽셀은 0이다.
  - 검증 오류 0.
- `tests/unit/core_ecs/test_foliage_component.cpp`: `SurfaceWetness` 장면 코덱 왕복, inspect 필터, flecs 스키마, `yun.scene.schema.json`이 모든 필드를 나열하는지.
- `tests/unit/runtime/test_runtime_material_cache.cpp`: `.yun.mat.json`의 `height` 슬롯과 시차·혼합 스칼라·불 값이 `PbrMaterialData`로 들어오는지.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **771/771 통과**(D9 766 + 새 시험 5: GPU 3, ECS 1, 재질 캐시 1), 엔진 코드 경고 0(`/W4 /WX`). 새 작업 트리라 `sdk/ts`에서 `npm ci`를 먼저 돌렸다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 준비(LOG_D4 "파이프라인") + D10 추가분
powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/fetch_assets.ps1 -List assets_d10.urls.txt
. .\scripts\vulkan_env.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
# D9 장면 생성(LOG_D9 재현) 뒤 D10 장면 생성(MCP: D9 로드 → material.write 2개 → scene.patch → 저장)
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d10.json" --scene "$D/forest_cabin_d9.yun.scene.json" --log "$D/out/scene_d10_stderr.log"
# MCP 측정(D9와 번갈아 3회), 기능별 분해(2회)
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d10.json --runs 3
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_d10_split.json --runs 2
# FLIP(캡처 폴더 docs/experiments/perf_budget/out/cap10 에 d9/ d10/ d9_bare/ d10_bare/ d10_rain/ base_d9/ base_d9_bare/ 시점별 lit.png)
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/perf_budget/steps/cmp_d10.json --scene "$D/forest_cabin_d9.yun.scene.json"
# 문서 이미지
python -P "$D/tools/make_shots_d10.py" docs/experiments/perf_budget/out/cap10
```

## 사람이 손댄 지점

- **0건**. 진단, 기능 설계·구현·시험, 장면 패치, 측정, 채점을 모두 에이전트가 했다.
- (d) 채점, D10에서 비를 끈 판단은 에이전트 판단이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. D10 장면과 재질 2개는 MCP `material.write`·`scene.patch`로 만들었다. 단계 파일 [`scene_d10.json`](scene_d/steps/scene_d10.json)은 튜닝 값을 바꿔 다시 만들 수 있게 임시 스크립트로 썼다(내용은 MCP 호출 목록 그대로).

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 튜닝·비교 캡처 | 임시 스크립트(시점·패치별 MCP 단계 JSON 생성 → `mcp_run.py`, 커밋하지 않음) | 패치 변형을 여러 시점에서 찍는 엔진 편집 도구가 없음. 장면 데이터는 만들지 않음 | 측정 |
| 회귀 기준 빌드 | 임시 git 작업 트리(65b8c15) 릴리스 빌드, 공용 ccache | 기존 빌드로 같은 장면을 찍기 위함. 측정 후 삭제 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`(기존) | 측정 전용 | 측정 |
| 문서용 이미지 | [`scene_d/tools/make_shots_d10.py`](scene_d/tools/make_shots_d10.py)(PIL, 캡처 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |

## 남은 문제

1. **출하 시점에서 효과가 작다.** 경로 D의 숲 바닥은 고사리·관목·풀이 거의 다 덮어서 바위 밑동·자갈길이 보이는 면적이 작다(FLIP 0.013~0.023). 효과는 지면 진단 시점과 비 변형에서 확인했다. 바위·길이 드러난 장면(물가 자갈밭, 산길)에서 더 쓸모 있다.
2. **식생·풀은 젖지 않는다.** 젖음은 지형·메시 G-Buffer만 받는다. 비 변형에서 잎이 마른 채로 보인다. 잎은 다공성이 낮아 암화는 작지만, 물막 광택은 식생 셰이더에도 넣을 수 있다.
3. **PDO의 눈에 띄는 차이는 작다.** 자갈길이 지형보다 3 cm 높고 시차 깊이도 3 cm라 교차선 변화가 1~2픽셀이다. 비스듬한 시선에서는 깊이가 `depth / cos`로 깊어지므로 얇은 양면 메시는 뒷면이 이길 수 있다(시험에서 확인, 문서 03에 `double_sided: false` 권고). 자갈길 메시는 문제없었다.
4. **웅덩이 반사는 하늘(IBL)뿐이다.** 웅덩이에 바위·나무가 비치지 않는다. 기존 화면 공간 하늘 차폐가 가려진 하늘을 어둡게 할 뿐 물체 색을 가져오지 않는다. 물(`WaterSurface`)의 SSR 행진을 불투명 웅덩이에도 쓰는 것이 후보다(디퍼드 조명 비용 증가).
5. **릴리스 빌드 오브젝트가 헤더 변경을 놓쳤다(빌드 인프라).** `SceneComponents` 헤더를 바꾼 뒤에도 일부 번역 단위가 다시 컴파일되지 않았다. 원인은 새 작업 트리에서 ccache 적중 오브젝트의 헤더 의존성이 기록되지 않은 것으로 추정한다(오래된 소멸자 확인, 근본 원인은 미확정). 릴리스 플레이어만 시작 시 `~SceneComponents`에서 접근 위반(0xC0000005)으로 죽었다. 빌드 폴더를 지우고 다시 빌드해 풀었다. 헤더 구조체를 바꾸는 작업은 클린 빌드를 권한다.
6. **"사진 착각" 미충족**(D8부터 같은 항목: 안개 가닥 모양, 오두막 형태).
