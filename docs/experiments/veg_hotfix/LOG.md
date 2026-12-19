# 항목 191 식생 핫픽스 — 잎 검은 테두리, 잔가지 소실, 계층 바람 분리

오너 근접 스크린샷에서 세 가지 문제가 보였습니다. 잎 가장자리에 검은 테두리(Dark Halo)가 생기고, 잎자루와 잔가지가 사라지며, 바람에 잎이 가지에서 떨어져 떠다녔습니다. 이 문서는 세 문제를 고친 기록입니다. 기준(base)은 origin/main `59696a7`, 장면은 경로 D `forest_cabin_d12`(1920×1080, RTX 3070 Laptop, release)입니다. 하지 못했거나 줄인 것은 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 정리했습니다.

## 결론

| 항목 | 결과 |
|---|---|
| 검은 테두리 | 컷아웃 텍스처의 알파 0 텍셀 RGB를 잎 색으로 채움(push-pull). 근접 쐐기풀 알베도에서 바뀐 픽셀의 86%가 밝아짐(평균 ΔL +0.03) |
| 잔가지·잎자루 | 밉 1~3에 가는 구조 알파 바닥값 0.5. 밉 3 기준 남는 비율 31~45% → 53~55%, 전체 덮임 증가 ≤ 9% |
| 계층 바람 | 피벗을 "줄기 축에 가장 가까운 정점"에서 "더 큰 조각과의 접점"으로 옮김(fir_b 42,357개 중 10,595개 이동). 각도는 줄기 1~3°, 가지 5~10°·1~2 Hz, 잎 15~30°·4~8 Hz, 이동 돌풍, 애니메이션 법선 적용 |
| 디버그 뷰 | `WindSettings.debug_view` 1(계층·가중치), 2(가중치). 잎 뿌리가 가지 끝에 맞닿음을 평면색으로 확인 |
| 성능(clear p50) | 13.32 → **13.66 ms (+0.34 ms)**, 예산 +0.5 ms·15.0 ms 이내 |
| 성능(storm p50) | 13.66 → **13.74 ms (+0.08 ms)**, 날씨 바람 상한(1.9배)과 호환 |
| 검증 | 검증 레이어 오류 0(clear, storm, 디버그 1·2, 기능 끔), 정상 프레임 파이프라인 생성 0 |
| 기본값 | 모두 켜짐. 끄는 방법: `WindSettings.hierarchy_motion`·`animated_normals`·`debug_view`, 환경 변수 `YR_CUTOUT_DILATE=0`·`YR_THIN_COVERAGE=0`·`YR_LEAF_ROOT_WEIGHT=0` |

## 1. 원인

1. **Dark Halo**: 메시 잎 텍스처 중 쐐기풀(nettle), 소나무 잔가지(pine twig), 묘목(sapling), 이끼(moss)는 알파 0 배경이 검정입니다. 다른 텍스처는 배경이 이미 채워져 있습니다. 로더 밉(`generate_mip_chain`)은 RGB를 박스 필터로 평균하므로, 밉 1부터 잎 가장자리 색이 검정과 섞였습니다. 알파 테스트를 통과한 가장자리 픽셀은 이 어두운 색을 그대로 보입니다.
2. **잔가지 소실**: Castaño 재스케일은 텍스처 전체의 덮인 비율만 맞춥니다. 그래서 폭 1~4텍셀인 잎자루와 잔가지는 밉 2~4에서 박스 평균 알파가 0.2~0.4로 떨어져 노이즈 테스트에서 대부분 버려졌습니다(thin.py 분석, 아래 표).
3. **잎 분리**: 기존 피벗 바람도 부모의 움직임을 누적했습니다. 문제는 잎 원소의 피벗이 "줄기 축에 가장 가까운 정점"이었다는 점입니다. 줄기 쪽을 향해 안으로 자란 잎은 잎 끝이 피벗이 되어, 잎자루 뿌리가 가지에서 떨어져 휘둘렸습니다. 피벗이 없는 종의 COLOR_0 가중치 바람은 잎 카드 전체에 같은 G 가중치를 주어 잎자루 끝도 미끄러졌습니다.

## 2. 변경

### 2.1 텍스처 (불러올 때만, 프레임 비용 0)

- `engine/asset/src/image_cutout.cpp`(신규)
  - `is_cutout_alpha`: sRGB이면서 텍셀의 90% 이상이 0/1 알파인 텍스처를 컷아웃으로 봅니다.
  - `dilate_cutout_rgb`: 컷오프 미만 텍셀의 RGB를 push-pull 피라미드로 가장 가까운 잎 색으로 채웁니다. 알파는 바꾸지 않습니다.
  - `preserve_thin_coverage`: 밉 1~3에서 덮인 텍셀이 있는 발자국의 알파를 최소 128(0.5)로 둡니다.
  - **적용 범위**: 알파 테스트·블렌드 재질(MASK/BLEND)의 기본색 텍스처만 처리합니다(`detail::is_cutout_material`, 텍스처 캐시 키 `|srgb-cutout`). 2인자 `generate_mip_chain`은 이전과 같아서 지형, BC 인코딩, VT, HLOD는 바뀌지 않습니다.
  - 범위를 이렇게 정한 이유: 처음에는 모든 sRGB 컷아웃 텍스처에 적용했습니다. 그러자 지형에 하얀 얼룩이 생겼고(지형 알파는 컷아웃이 아님), OPAQUE 재질에서는 알파 0 아래 RGB가 바뀌어 보였습니다. 이 두 번째 문제를 디버그 테스트 2개(`Foliage part materials honor alpha_mode and uv_transform`, `Material alpha_mode and uv_transform reach the mesh G-Buffer`)가 잡았습니다. 경로 D 식생 재질은 모두 MASK라, 범위를 좁힌 뒤 다시 찍은 근접 캡처 12장(6시점 × lit/albedo)은 이전과 픽셀 단위로 같습니다.
- **A2C와 레벨별 스케일 비교**: G-Buffer에 MSAA가 없어 하드웨어 A2C는 컷오프 테스트와 같아집니다. MSAA G-Buffer는 예산을 넘습니다. 그래서 기존 확률적 커버리지(TAA) + Castaño 레벨 스케일에 바닥값을 더했습니다. 비용은 불러오기 시간뿐입니다.

thin.py 분석(가는 구조 = 폭 4텍셀 이하, 기대 유지 비율. 전체는 `results/thin_coverage_analysis.txt`):

| 텍스처 | 밉 2 Castaño → 바닥값 | 밉 3 Castaño → 바닥값 | 밉 3 덮임 증가 |
|---|---|---|---|
| fir/sapling twig | 0.60 → 0.66 | 0.44 → 0.55 | +8% |
| pine twig | 0.60 → 0.65 | 0.45 → 0.54 | +2% |
| nettle | 0.56 → 0.64 | 0.38 → 0.53 | +5% |
| shrub04 | 0.62 → 0.73 | 0.31 → 0.54 | +1% |
| fern | 0.61 → 0.67 | 0.38 → 0.53 | +9% |

밉 4는 덮임이 +2~16%, 밉 5는 +5~26% 늘어 적용하지 않았습니다(`YR_THIN_COVERAGE` 기본 3).

### 2.2 피벗 굽기 (`engine/render/pbr/src/foliage_pivot.cpp`)

- 조각마다 크기 등급(log2)별 격자에 정점과 긴 조각의 모서리 표본을 넣습니다. 각 조각은 자기보다 1.5배 넘게 큰 조각이나 줄기의 점 중 가장 가까운 것을 접점으로 찾습니다(반경 min(1.5셀, 조각 크기의 절반), 셀 = max(키의 2%, 크기/512)). 찾지 못하면 이전 부착점 둘레 1.5셀에서 다시 찾습니다.
- 굽기 시간(fir_b, 33만 정점): 정점마다 질의하면 10.2 s, 크기 등급 격자로 4.47 s, 섬마다 후보를 모으고 반경을 절반 크기로 줄여 **1.44 s**입니다. 메시마다 병렬로 돌며, 프로세스 전체(불러오기 + 5프레임)는 24.8 → 25.1 s(+0.26 s)입니다.
- 접점 통계(`results/pivot_bake_log.txt`):

| 메시 | 원소 | 접점 피벗 | 1/4 크기 넘게 이동 |
|---|---|---|---|
| fir_b | 42,357 | 42,268 | 10,595 |
| pine_b | 20,250 | 19,877 | 11,949 |
| sapling_b | 16,062 | 15,497 | 4,792 |
| alder | 381 | 228 | 169 |
| shrub04 | 527 | 436 | 287 |

### 2.3 바람 셰이더 (`shaders/pbr/foliage_wind.slang`, CPU 거울 `foliage_wind_math.cpp`)

- `hierarchy_motion`(기본 켬):
  - 줄기 1~3°(인스턴스 변이).
  - 가지 `branch_flutter` × 5~10°, 1~2 Hz.
  - 잎 `leaf_jitter` × 15~30°, 4~8 Hz, 비틀기는 굽힘의 절반.
  - 원소·인스턴스마다 위상과 주기(0.85~1.15배) 변이.
  - 세기 응답은 s/(1+0.3·max(s−1,0))라, 날씨 바람 상한(1.9배)에서도 각도가 과하게 커지지 않습니다.
- **이동 돌풍**: 바람 방향으로 흐르는 사인 전선(파장 max(0.5·turbulence, 1) m)이 원소 피벗 위치마다 세기를 ±50% 바꿉니다.
- **잎 뿌리 가중치**: 피벗 원소의 회전은 피벗 둘레라 뿌리(가중치 0)는 부모만큼만, 끝(가중치 1)은 자기 회전까지 움직입니다. 피벗이 없는 종은 COLOR_0.g에 "피벗에서의 거리 / 크기"를 곱합니다.
- **애니메이션 법선**(`animated_normals`, 기본 켬): 같은 회전을 법선에 적용합니다. 이전 프레임 바람으로 쓰는 속도 버퍼 규칙은 그대로라 TAA 잔상이 없습니다(연속 프레임 샷 참고).
- **디버그 뷰**(`debug_view`): 1은 줄기 회색, 가지 깊이별 빨강·주황·노랑·보라, 잎은 검은 녹색(뿌리) → 밝은 녹색(끝)입니다. 2는 가중치 파랑(0) → 빨강(1)입니다.

### 2.4 컬링 여유 (`FoliagePivots::branch_reach`·`leaf_reach`)

첫 구현은 새 각도 × 나무 지름을 컬링 여유로 썼습니다. 그러자 Hi-Z 가림 제외가 3,647 → 1,054개로 줄고, 보이는 인스턴스 46,932 → 50,868개, 그림자 캐스터 1,254 → 1,566개로 늘었습니다. 결과는 clear p50 +0.82 ms, storm +0.99 ms로 예산 초과였습니다. 그래서 굽기에서 정점이 따르는 사슬(4단계)의 가지 피벗까지 거리 합 최댓값과 잎 피벗까지 거리 최댓값을 구했습니다. 여유 = 1.5(돌풍) × 1.25(합성) × (10°·가지 도달 + 45°·잎 도달)입니다. 이렇게 바꾼 뒤 보이는 인스턴스는 45,836개, 그림자 캐스터는 1,136개로 기준보다 오히려 적습니다. 단위 테스트가 최악 변위 ≤ 새 여유 < 이전 여유를 확인합니다.

## 3. 성능

perf_gate `pathd_weather.json` 기준입니다. 측정 중 다른 프로그램의 GPU 부하(perf_gate `bg`)가 수시로 10~25%로 올라 p50이 2 ms까지 흔들렸습니다. 그래서 base와 new를 번갈아 돌리고, GPU 유휴(bg 0%)를 기다린 실행만 비교했습니다(`results/perf_quiet_pairs.json`).

| 경우 | base p50 (5회) | new p50 (5회) | 차이 |
|---|---|---|---|
| clear | 13.32 ms | 13.66 ms | **+0.34 ms** |
| storm | 13.66 ms | 13.74 ms | **+0.08 ms** |

- 기준 13.21 ms(오너 기록)와 base 13.32 ms는 같은 수준입니다.
- 패스별 GPU 시간(단일 프레임 8개 중앙값, `results/pass_profile_median8.txt`): 총 GPU는 clear 12.22 → 12.19 ms, storm 11.93 → 11.97 ms로 같습니다. 식생 G-Buffer는 5.37 → 5.67 ms(+0.30 ms, 계층 각도 ALU)이고, 줄어든 인스턴스가 이를 상쇄합니다.
- 잡음이 큰 시간대의 같은 빌드 A/B(`results/perf_gate_new_ab_toggles_noisy.txt`): 계층 켬 14.74 ms, 끔 14.89 ms로 계층 모션 자체 비용은 측정 잡음 아래입니다.
- 힙 p99 6,638(예산 9,000), 정상 프레임 파이프라인 생성 0입니다.
- 검증 레이어 켠 실행(clear → storm → 디버그 1 → 디버그 2 → 기능 끔)에서 오류는 0입니다.
- 디버그 빌드 전체 테스트(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 828개 중 827개 통과, 컴파일 경고 0입니다. 실패 1개는 원래부터 실패하던 `Terrain G-Buffer pass fits the 1080p budget`(3.23 ms > 2.0 ms)입니다(`results/debug_tests.txt`).

## 4. 캡처

전체 원본(PNG)과 합성 샷은 `C:\Users\yph20\AppData\Local\YunReal\hotfix_veg_shots\`(raw/는 1920×1080 원본)에 있습니다. 저장소에는 1280폭으로 줄인 주요 샷만 둡니다. 정지 비교는 `WindSettings.strength = 0`, 그 외는 장면 기본 바람(0.6, 돌풍 0.6)입니다. 아래 표의 경로는 모두 `docs/experiments/veg_hotfix/` 기준입니다.

| 샷 | 내용 |
|---|---|
| `shots/ab_albedo_nettle_close.jpg` | 쐐기풀 근접 알베도(×2.2 표시): 잎 가장자리 검은 점이 사라짐 |
| `shots/ab_albedo_pine_close.jpg`, `shots/ab_albedo_pine.jpg` | 소나무 잔가지 알베도: 검은 테두리 감소, 가는 바늘 유지 |
| `shots/ab_still_nettle_close.jpg`, `shots/ab_still_pine.jpg`, `shots/ab_still_alder_leaves.jpg` | 최종 이미지 전후(아래 3배 확대는 가장 밝아진 영역) |
| `shots/wind_seq_before_*.jpg`, `shots/wind_seq_after_*.jpg` | 2프레임 간격 연속 4장(오리나무, 소나무). 잔상 없음, 프레임 간 바뀐 픽셀 비율은 base와 비슷(22~41%) |
| `shots/debug_alder_leaves.jpg`, `shots/debug_pine.jpg`, `shots/debug_canopy_up.jpg` | 최종 이미지, 디버그 1(계층), 디버그 2(가중치), 디버그 1 조명 |

전후 픽셀 통계는 `results/ab_stats.jsonl`에 있습니다. 쐐기풀 근접 알베도는 바뀐 108,184픽셀 중 93,274픽셀이 밝아졌습니다(평균 ΔL +0.0295). 기능을 끈 new(`YR_CUTOUT_DILATE=0 YR_THIN_COVERAGE=0`) 정지 이미지는 6개 시점 모두 base와 픽셀 단위로 같습니다(차이 0픽셀). 그래서 정지 이미지의 변화는 텍스처 처리에서만 오고, 끄면 이전과 같아진다는 것을 확인했습니다.

## 5. 재현

```powershell
# 근접 캡처 (new = 이 트리, base = --root <origin/main 빌드 트리>)
python -P docs/experiments/veg_hotfix/tools/closeup.py --tag new_f --patch '[{"op":"replace","path":"/entities/62/components/WindSettings/strength","value":0}]' --views alder_leaves,nettle_close,pine
python -P docs/experiments/veg_hotfix/tools/closeup.py --tag new_wind --views alder_leaves,pine --seq 4 --aovs lit
# 합성
python -P docs/experiments/veg_hotfix/tools/make_shots.py ab <base_cap> <new_cap> nettle_close out.jpg albedo
# 성능
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_weather.json --runs 3 --only pathd_d12_clear,pathd_d12_storm
```

## 6. 남은 문제

- 피벗이 없는 종(고사리, 쐐기풀)은 계층 각도를 받지 않고 뿌리 가중치 보정만 받습니다(IMPOSSIBLE.md 3).
- 큰 메시의 피벗 굽기가 1.4~1.7 s 걸립니다. 에셋 캐시에 굽는 작업은 별도입니다(IMPOSSIBLE.md 6).
- `pine_close` 시점의 줄기 윗부분에 UV가 늘어난 텍스처가 보입니다. base에도 같은 모습이라 이 핫픽스와 무관한 에셋 문제입니다.
