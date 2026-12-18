# 경로 D 2.5단계 묶음4 (D12): 나무 Pivot Painter 계층 바람 + 잎 역광 투과 + 원경 임포스터 전환

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D11.md`](LOG_D11.md)(14/14, MCP p50 12.39 ms). 비용 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 10절, 킬한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md)("2.5단계 묶음4").

## 결론 (한 줄)

식생 메시를 불러올 때 Pivot Painter 피벗을 자동으로 굽고(에셋 변경 없음), 정점 셰이더가 가지 → 잔가지 → 잎 원소를 각자 부착점 둘레로 돌리는 계층 바람(`FoliageSpecies.pivot_wind`)을 넣었다. 바람 변위는 LOD1 → 임포스터 교차 페이드 앞에서 0이 되게 줄여 정지 임포스터와 팝핑 없이 이어진다. 잎 역광 투과는 엽록소 색 투과 + 잎 뒤 하늘빛(`PostProcessVolume.foliage_transmission`)으로 보강했다. 중경 SDF 알파 커버리지는 구현·측정 뒤 **킬**했다(가는 바늘잎에서 밉 커버리지가 무너짐). 공용 ccache가 다른 작업 트리 헤더를 의존성으로 남기던 문제는 런처로 **근본 수정**했다.

- 묶음 비용(p50, D11과 번갈아): 플레이어 시점 **+0.48 ms**, review_cam **+0.46 ms**. 거의 전부 Pivot 바람의 `foliage_gbuffer` 정점 비용(+0.47 ms)이고, 잎 투과는 디퍼드 조명 +0.02 ms
- 1080p p50: **12.99 / 13.09 ms**(같은 세션 D11 12.51 / 12.63). 기준 ≤16.67, 권장 ≤14.5 충족
- 검증 오류 0, D11 회귀 FLIP 0(새 빌드 D11 = 기존 빌드 D11, 4개 시점), 실사도 14/14 유지
- 기존 시험: Debug 전체 **782/783**. 실패 1건은 D11부터 기존 실패인 지형 GPU 시간 예산 시험(2.03 ms, 한도 2.0 ms)

(두 값은 플레이어 시점 / review_cam.)

## 목표와 가드레일 (요청 그대로)

| 가드레일 | 기준 | **D12** | 판정 |
| --- | --- | --- | --- |
| 1080p 프레임 | p50 ≤16.67 ms(권장 ≤14.5, 현재 12.39) | **12.99 / 13.09 ms** | 충족(여유 3.7 ms) |
| 검증 오류 0 | | 검증 켠 D12(바람 켬, Pivot 바람·투과 켬) 1080p 240프레임 `validation_errors: 0`, 레이어 삽입 줄 2개, VUID 0줄(아래 (e)) | 충족 |
| 실사도 | 14/14 하락 금지 | **14/14**(아래 채점) | 충족 |
| 기존 시험 | 통과(Terrain G-Buffer 2.0 ms 시험은 기존 실패로 제외 가능) | Debug 전체 **782/783**, 엔진 경고 0. 실패 1건은 그 지형 GPU 시간 예산 시험(수평선 + 타일 반복 완화 2.03 ms, 한도 2.0 ms, D11 기록과 같은 값). 이 묶음은 지형 패스를 바꾸지 않았다 | 충족(새 실패 0) |
| 회귀 FLIP | 새 기능을 켜지 않은 장면은 그대로 | 새 빌드 D11 vs 기존 빌드(3b529c1) D11: **0**(4개 시점 FLIP 0, SSIM 1, 바람 끔). 바람을 켠 D11은 원경 바람 페이드만큼 다르다(아래) | 충족 |
| 효과 미달 | 킬·IMPOSSIBLE/로그 기록 | SDF 알파 킬, IMPOSSIBLE "2.5단계 묶음4" | 기록 |

## 기법별 판정

| 요청 기법 | 결과 | 근거 |
| --- | --- | --- |
| Pivot Painter 계층 바람 | **채택**(`pivot_wind`, D12 나무·관목 11종) | 피벗을 로드 때 자동으로 굽는다(아래 표). 회전만 쓰므로 조각이 늘어나지 않는다. CPU 거울 시험: 카드 모서리 길이 변화 **2.6×10⁻⁶**(평행 이동 가중치 바람 **0.21**, 21% 늘어남), 카드 끝 이동 0.43 m(가지를 따라감). 비용 +0.47 ms(G-Buffer 정점) |
| 원경 LOD에서 WPO 끄기 | **채택**(모든 종) | 바람 변위가 LOD1 → 임포스터 교차 페이드 시작 거리(`impostor_distance_m − fade_width_m`)에서 0, 그 앞 LOD1 범위의 마지막 40%(최소 그 거리의 1/4) 구간에서 smoothstep. GPU 시험: 임포스터 띠의 LOD1(37 m)은 바람을 켜도 끈 것과 비트 동일, 12 m는 20텍셀 넘게 흔들림 |
| 원경 옥타헤드럴 임포스터와 매끄러운 전환 | **채택(기존 + WPO 페이드)** | 기존 반구 옥타헤드럴 8×8 임포스터와 디더 교차 페이드를 그대로 쓴다. 정지 임포스터로 넘어가기 전에 LOD1이 이미 멈춰 있어, 흔들리던 메시가 갑자기 멈추는 팝핑이 없다 |
| 근경 잎 역광 투과(SSS 근사) | **채택**(`foliage_transmission` 0.4) | 기존 얇은 투과(wrap + 역광 로브)에 (1) 투과 색을 알베도²/휘도 쪽으로(엽록소 투과가 더 채도 높은 노랑 연두), (2) 잎 뒤 하늘빛 irradiance(−N) × 투과량을 더했다. GPU 시험: 역광 잎의 녹색 비율 +0.02 넘게, 밝기 70% 넘게 유지. 출하 시점 평균 밝기 +4.5%, 그늘 5% 분위 +12%, 대비(표준편차) −1%. 비용 +0.02 ms |
| 중경 SDF 알파 커버리지 | **킬** | 밉마다 평균한 부호 거리 + 커버리지 보존 오프셋으로 구현·시험했다. 굵은 잎(원판)은 맞지만 경로 D의 주력인 1텍셀 바늘잎은 텍셀보다 가늘어 레벨마다 거리 평균이 0 근처로 뭉친다. 목표 커버리지 0.25에서 텍셀 통과 비율 0.46 / 0.17 / 0.17 / 0.35 / 0.56(128² → 8²), 이중선형 복원 뒤 면적 0.28 / 0.063 / **0.008** / 0.20 / 0.36. GPU 25 m 시험: 기존 디더 288 px 덮음 대비 SDF 21~131 px. IMPOSSIBLE 참조 |

## 엔진 변경

자세한 설명은 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md) 4절 "Pivot Painter 계층 바람"·"원경 바람(WPO) 끄기"와 2절 "잎 투과"에 있다.

1. **피벗 굽기**(`engine/render/pbr/src/foliage_pivot.cpp`, `render::foliage::bake_pivots`): 위치를 크기 1e-5배 격자로 용접하고 union-find로 섬(연결 조각)을 나눈다. 수직축에서 0.03·H + 0.05 m 안이면서 지면 근처에서 시작하거나 키의 30% 넘게 뻗은 섬이 줄기다. 나머지 섬마다 부착점(줄기 축에 가장 가까운 정점), 축(부착점 → 무게중심), 길이, 부모를 찾는다. 부모는 그 섬의 정점에서 1.5칸 안에 있는, 1.5배 넘게 긴 섬(정점 + 긴 섬의 모서리 표본 격자)이고 없으면 줄기다. 깊이가 4(`kMaxFoliagePivotDepth`) 이상인 잔가지는 3단계 조상에 붙인다(셰이더가 4단계만 따라가므로 잘린 사슬이 떨어져 나가지 않게). 원소는 32바이트(`FoliagePivotElement`).
2. **업로드**(`runtime_foliage.cpp`): 메시마다 굽고 `[정점 원소 id..., (16바이트 정렬) 원소...]` 스토리지 버퍼 하나를 올린다. 로그 `Foliage pivots <메시>: N elements (L leaves, max depth D), T of V vertices on the trunk`.
3. **셰이더**(`foliage_wind.slang`, 바인딩 8 `g_pivots` uint4): 자식부터 부모로 원소를 돌린다(Rodrigues, 가지 0.08 rad·잎 0.2 rad × 세기, 잎은 자기 축 비틀기 0.3 rad, 원소 해시로 위상·진동수, 긴 원소일수록 느림). 마지막으로 줄기 굽힘을 원래 길이로 다시 맞춘다. G-Buffer는 이번 프레임과 이전 프레임(속도 버퍼) 위치를 원소를 한 번 읽어 함께 계산한다(첫 구현 `foliage_gbuffer` +0.77~0.93 ms → +0.47 ms). CPU 거울: `foliage_wind_math.cpp`(경계 확장 상한 포함).
4. **원경 바람 페이드**(`render::foliage::wind_lod_band`, `FoliageDrawConstants.wind_lod`): G-Buffer·그림자 정점 셰이더가 인스턴스 거리로 바람 세기를 줄인다. 상호작용체 밀림은 줄이지 않는다.
5. **잎 투과**(`thin_translucency.slang` `thin_transmission_tint`, `deferred_lighting.slang`): `PbrCameraData.foliage_transmission` → `ssr_params.y`. 0이면 비트 동일.
6. **ECS·스키마**: `FoliageSpecies.pivot_wind`(Glaze 반영, 장면 스키마), `PostProcessVolume.foliage_transmission`(Glaze 반영, flecs 멤버, TS 정의 `sdk/ts/yunreal.d.ts`).
7. **빌드 캐시 런처**(`cmake/tools/yr_ccache_launcher.cpp`, `cmake/BuildCache.cmake`): 아래 "ccache 근본 수정".

### 장면 메시별 피벗 굽기 결과 (D12 로드 로그)

| 메시 | 원소 | 잎 원소 | 최대 깊이 | 줄기 정점 / 전체 |
| --- | --- | --- | --- | --- |
| hemlock (LOD0 / LOD1) | 2,760 / 1,283 | 2,440 / 1,127 | 2 / 1 | 242 / 35,888 |
| spruce | 2,463 / 1,163 | 2,254 / 1,061 | 2 / 1 | 404 / 32,384 |
| pine_b | 20,250 / 4,250 | 14,146 / 3,038 | 3 / 3 | 41,155 / 390,136 |
| fir_c | 42,340 / 7,592 | 36,875 / 6,461 | 3 / 3 | 23,290 / 308,460 |
| fir_b | 42,357 / 7,583 | 36,525 / 6,314 | 3 / 3 | 41,155 / 332,089 |
| alder | 381 / 152 | 330 / 135 | 2 / 2 | 298 / 3,805 |
| sapling_b | 16,062 / 3,548 | 14,263 / 2,963 | 3 / 3 | 1,033 / 177,003 |
| shrub02·03·04 | 416·163·527 | 391·115·472 | 2·3·3 | 0·194·296 |

- pine_b·fir·sapling은 깊이 4~5 사슬이 있어(첫 구현 로그 "max depth 5") 3단계 조상에 붙였다. 고사리·쐐기풀(잎 1~20개, 대부분 정점이 한 덩어리)은 계층이 거의 없어 D12에서도 기존 바람을 쓴다.

## 장면 변경 (D11 → D12)

장면 [`forest_cabin_d12.yun.scene.json`](scene_d/forest_cabin_d12.yun.scene.json)은 [`scene_d/steps/scene_d12.json`](scene_d/steps/scene_d12.json)(MCP `scene.load` D11 → `scene.patch` → `scene.save`)으로 만들었다. 엔티티 수·순서는 같다.

| 바꾼 곳 | 값 | 이유 |
| --- | --- | --- |
| `FoliageField` 종 0~4, 10~15(나무 7종·관목 3종·어린나무) | `pivot_wind: true` | 계층 바람. 고사리·쐐기풀(5~9)은 그대로 |
| `PostProcessVolume`(엔티티 3 `sky`) | `foliage_transmission: 0.4` | 0 / 0.25 / 0.4 / 0.6을 비교했다. 0.6은 그늘진 덤불이 밝아져 평평해 보였고(5% 분위 +0.009 → +0.015) 0.25는 차이가 작았다 |

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D11과 번갈아, 설정 [`../perf_budget/steps/bench_pathd_d12.json`](../perf_budget/steps/bench_pathd_d12.json), 배경 GPU 0%):

| 앵글 | D11 회차별 p50 (ms) | D11 중앙값 | D12 회차별 p50 (ms) | **D12 중앙값** | GPU D11 → D12 |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 12.62 / 12.40 | 12.51 | 12.98 / 12.99 | **12.99** | 11.19 → 11.78 |
| review_cam | 12.67 / 12.58 | 12.63 | 13.16 / 13.01 | **13.09** | 11.28 → 11.76 |

- 패스별(중앙값): `foliage_gbuffer` 4.81 → 5.29 ms(**+0.48**, review_cam +0.47), `pbr_deferred_lighting` +0.02~0.10 ms, 그 밖 ±0.03 ms. `foliage_shadow_*`는 변화 없음(D7부터 먼 캐스케이드는 임포스터 캐스터이고, 가까운 캐스케이드 정점 수가 작음).
- 첫 구현(이번 프레임·이전 프레임 위치를 따로 계산, 원소를 u32 8번 읽음)은 3회 측정에서 +0.79 / +1.06 ms였다(`foliage_gbuffer` +0.77 / +0.93). 두 위치를 한 번의 사슬 순회로 계산하고 원소를 uint4 두 번에 읽도록 바꿔 절반으로 줄였다. 결과 이미지는 비트 동일하다.

**분해**([`../perf_budget/steps/bench_d12_split.json`](../perf_budget/steps/bench_d12_split.json), D12에서 하나씩 끔, 번갈아 2회 중앙값, ms):

| 변형 | 플레이어 p50 | GPU | `foliage_gbuffer` | `pbr_deferred_lighting` | review_cam p50 | GPU | `foliage_gbuffer` | 몫 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| D12(전부 켬) | 12.98 | 11.77 | 5.27 | 1.11 | 13.02 | 11.83 | 5.38 | |
| Pivot 바람 끔 | 12.53 | 11.31 | 4.85 | 1.08 | 12.46 | 11.22 | 4.80 | Pivot **+0.45 / +0.55** |
| 잎 투과 끔 | 12.93 | 11.79 | 5.30 | 1.08 | 13.07 | 11.87 | 5.41 | 투과 **+0.05 / −0.05**(디퍼드 +0.02 / +0.06) |

- 묶음 비용은 사실상 Pivot 바람의 G-Buffer 정점 비용이다. 잎 투과는 디퍼드 조명의 반투과 픽셀에서 조도 표본 하나(−N)를 더 읽을 뿐이라 측정 잡음 안이다.

## 화질 (FLIP)

- 캡처 조건은 D11과 같다. 바람을 끄고, 시점마다 새 플레이어를 띄워 48프레임째를 찍었다(1920×1080, [`scene_d/tools/capture_views.py`](scene_d/tools/capture_views.py)). 비교 단계: [`../perf_budget/steps/cmp_d12.json`](../perf_budget/steps/cmp_d12.json).
- **회귀**: 새 빌드로 찍은 D11과 기존 빌드(3b529c1, 임시 작업 트리 릴리스 빌드)의 D11은 4개 시점 모두 FLIP 0, SSIM 1이다. 바람을 켜면 D11도 원경 바람 페이드만큼 바뀐다(아래 "바람 켬 회귀"). 평행 이동 바람 경로 자체는 셰이더 재구성 전후 비트 동일(바람 켬 D11 플레이어 시점, 바뀐 픽셀 0)이다.
- **D12 vs D11**(바뀐 것은 잎 투과뿐. 바람을 끈 캡처에서 `pivot_wind`만 켠 D12는 D11과 비트 동일)

| 시점 | FLIP 평균 | SSIM | 평균 밝기 | 그늘 5% 분위 |
| --- | --- | --- | --- | --- |
| review_cam | 0.110 | 0.9915 | 0.293 → 0.307 | 0.098 → 0.108 |
| 플레이어 시점 | 0.112 | 0.9916 | 0.289 → 0.302 | 0.085 → 0.095 |
| 호수 | 0.050 | 0.9974 | 0.563 → 0.568 | 0.147 → 0.159 |
| 오두막 | 0.103 | 0.9889 | 0.277 → 0.290 | 0.065 → 0.079 |

- 픽셀 변화는 작다(플레이어 시점 RGB 평균 +3.0 / +4.0 / +0.1 단계, 16단계 넘게 바뀐 픽셀 0.9%). FLIP 평균이 0.1대인 것은 화면 대부분인 잎 전체가 조금씩 밝고 노래졌기 때문이다.

- **바람 켬 회귀**: 바람을 켠 D11 플레이어 시점·review_cam(48프레임)을 기존 빌드와 비교하면 픽셀 19 / 21%가 바뀌고 8단계 넘게 바뀐 픽셀은 4.2 / 4.4%다. 거의 전부 관목(임포스터 14 m, 교차 페이드 8 m가 6 m에서 시작)이다. 새 빌드에서 관목은 4.5~6 m에서 멈추고, 그 밖 관목은 정지 임포스터와 같은 자세로 디더 교차 페이드한다. 나무는 교차 페이드 시작(37~102 m) 앞에서 멈춘다. 이 차이는 의도한 동작이다(남은 문제 3).
- 첫 구현은 교차 페이드가 LOD1보다 앞에서 시작하는 관목에서 페이드 폭이 0이라 6 m에서 바람이 끊겼다(움직이던 관목이 갑자기 멈춤). 페이드 폭을 거리의 1/4 이상으로 두어(관목 4.5 → 6 m) 고쳤고 CPU 시험에 넣었다.

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

비교 이미지: [`d12_player_compare.jpg`](shots/d12_player_compare.jpg), [`d12_review_cam_compare.jpg`](shots/d12_review_cam_compare.jpg), 투과 세기 비교 [`d12_transmission_compare.jpg`](shots/d12_transmission_compare.jpg), 포트폴리오 컷 [`d12_player_1080p.jpg`](shots/d12_player_1080p.jpg).

| 항목 | D11 | **D12** | D12 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 같다 |
| 2. 재질 디테일 | 2 | 2 | 같다 |
| 3. 식생 | 2 | 2 | 역광 오리나무·관목 잎이 노랑 연두로 비치고 그늘 잎이 하늘빛을 받는다. 바람에서 가지 카드가 늘어나지 않고 통째로 흔들린다(정지 캡처로는 보이지 않음) |
| 4. 조명 | 2 | 2 | 해 질 녘 역광 투과가 더 읽힌다. 그늘이 조금 밝아졌지만 대비(표준편차)는 −1%로 유지 |
| 5. 대기 | 2 | 2 | 같다 |
| 6. 접지 | 2 | 2 | 같다 |
| 7. 무결함 | 2 | 2 | 바람 켠 근경 나무에서 가지·잎 카드가 줄기에서 떨어지거나 늘어나는 곳이 보이지 않는다. 임포스터 전환 거리의 LOD1은 정지 상태라 팝핑 없음 |
| **합계** | **14** | **14** | |

**"사진으로 착각할 만한가": 아니오.** 헌장 (d)는 여전히 미충족으로 적는다(D8부터 같은 항목).

## 기준 충족 여부 (D11 → D12)

| 기준 | D11 | **D12** | D12 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건 |
| (b) 걸어 다님 | 충족 | **충족** | 충돌체 변경 없음 |
| (c) 60 FPS 초과 | 충족(12.39 ms) | **충족(MCP p50 12.99 ms, 약 77 FPS)** | 위 "프레임 시간" |
| (d) 사실감 | 14/14 | **14/14, 사진 착각 아니오** | 위 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D12 플레이어 시점 1080p 240프레임(헤드리스, 검증 켬, 바람 켬). 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), VUID 0줄, `validation_errors: 0` |

## 회귀 시험

- `tests/unit/pbr/test_pbr_foliage_pivot.cpp`(새 파일)
  - CPU: 줄기 상자 + 가지 + 카드 2장 메시에서 줄기 정점은 원소 없음, 가지는 줄기에 붙은 깊이 0 원소(부착점이 줄기 쪽 끝), 카드 2장은 가지에 붙은 깊이 1 잎 원소.
  - CPU: Pivot 바람은 모든 조각의 모서리 길이를 지킨다(상대 변화 < 10⁻⁴), 평행 이동 바람은 0.01 넘게 늘인다, 카드 끝이 가지를 따라 움직인다, 경계 확장 상한 ≥ 실제 최대 변위.
  - CPU: 바람 LOD 띠(14 / 45 / 6 m → 29~39 m, 관목 10 / 14 / 8 m → 4.5~6 m), 띠 안 단조 감소, 임포스터 없는 종은 페이드 없음, 페이드 0이면 상호작용체만 남음.
  - GPU: 임포스터 띠의 LOD1(37 m)은 바람 켬 = 끔 비트 동일, 12 m는 20텍셀 넘게 흔들림(피벗 버퍼 실제 바인딩).
  - GPU: 역광 잎 투과 보강이 녹색 비율을 올리고 밝기를 70% 넘게 유지.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **782/783**(D11 778 + 새 시험 5), 엔진 코드 경고 0(`/W4 /WX`, 경고는 외부 의존성 fastgltf·simdutf·quickjs뿐). 새 작업 트리라 `sdk/ts`에서 `npm ci`를 먼저 돌렸다. 한 번에 63분 걸렸다.
  - 실패 1건 `Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU`: 수평선 + 타일 반복 완화의 `terrain_gbuffer` 2.03 ms(한도 2.0 ms). D11 "회귀 시험"에서 기준 커밋 빌드도 같은 PC에서 같은 값으로 실패함을 확인한 기존 문제다(남은 문제 7).

## ccache 근본 수정 (D11 "남은 문제" 4)

D11에서 규명한 문제: 공용 ccache가 캐시 적중 때 처음 컴파일한 작업 트리의 `/showIncludes` 출력(절대 경로)을 재생해, ninja 헤더 의존성이 다른 작업 트리 헤더를 가리켰다. 이 작업 트리의 헤더를 고쳐도 재컴파일되지 않아 `Impl` 배치가 어긋난 오브젝트가 섞였다.

- **수정**: `cmake/BuildCache.cmake`가 Windows + MSVC + Ninja에서 설정 때 `cmake/tools/yr_ccache_launcher.cpp`를 `try_compile`로 빌드해 `${CMAKE_BINARY_DIR}/yr_ccache_launcher.exe`로 둔다(소스 해시가 바뀔 때만 다시 빌드). 런처는 `cmake -E env` 대신 `CCACHE_*` 환경을 설정하고 ccache를 실행한 뒤, 표준 출력에서 `/showIncludes` 접두어(`CMAKE_CL_SHOWINCLUDES_PREFIX`, 한국어 MSVC는 "참고: 포함 파일:")로 시작하는 줄 가운데 `CCACHE_BASEDIR` 밖 경로를 찾는다. 경로 구성 요소 중 이 작업 트리 최상위 항목(`engine`, `tests`, `build` 등)과 맞는 지점부터 이 작업 트리로 바꿔, 그 파일이 있으면 바꾼다(찾은 다른 작업 트리 접두어는 캐시). 표준 오류·종료 코드는 그대로 넘긴다. 런처를 만들지 못하면 경고하고 예전 방식으로 돌아간다.
- **확인**: 런처를 켠 첫 릴리스 빌드(캐시 적중 90%) 뒤 `ninja -t deps`로 본 오브젝트 1,281개의 의존성에서 다른 작업 트리 경로 **0줄**(이 작업 트리 상대 경로 5,286줄, 나머지는 CPM 캐시·Vulkan SDK 공용 경로). 이어서 공용 헤더(`foliage.hpp`·`components.hpp`)를 바꾸자 증분 빌드가 의존 오브젝트 378개를 다시 컴파일했다(D11에서는 0개). 이 묶음의 나머지 빌드는 모두 증분(클린 없음)이었고 접근 위반·배치 불일치가 없었다. 이 작업 트리에 처음 만든 Debug 빌드(대부분 캐시 적중)도 오브젝트 1,283개의 의존성에 다른 작업 트리 경로가 0줄이었다.
- **문서**: [`AGENTS.md`](../../../AGENTS.md) 빌드 캐시 항목에 런처와 확인 방법을 적었다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 준비(LOG_D4 "파이프라인") + D7~D11 장면 생성(각 LOG 재현)
. .\scripts\vulkan_env.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d12.json" --scene "$D/forest_cabin_d11.yun.scene.json" --log "$D/out/scene_d12_stderr.log"
# MCP 측정(D11과 번갈아), 분해
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d12.json --runs 2
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_d12_split.json --runs 2
# 캡처(폴더 docs/experiments/perf_budget/out/cap12 에 base_d11/ d11/ d12/ d12_tr025/)
python -P "$D/tools/capture_views.py" --scene "$PWD/$D/forest_cabin_d12.yun.scene.json" --out docs/experiments/perf_budget/out/cap12/d12
#   투과 0.25: --views player --patch <[{"op": "replace", "path": "/entities/3/components/PostProcessVolume/foliage_transmission", "value": 0.25}]>
#   바람 켬: --patch <[{"op": "replace", "path": "/entities/62/components/WindSettings/enabled", "value": true}]>
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py docs/experiments/perf_budget/steps/cmp_d12.json --scene "$D/forest_cabin_d11.yun.scene.json"
# 문서 이미지
python -P "$D/tools/make_shots_d12.py" docs/experiments/perf_budget/out/cap12
```

## 사람이 손댄 지점

- **0건**. 설계·구현·시험, 장면 패치, 측정, 채점, 킬 판단을 모두 에이전트가 했다.
- 투과 세기 0.4와 (d) 채점은 에이전트 판단이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. 피벗은 엔진이 로드 때 굽고, D12 장면은 MCP `scene.patch`로 만들었다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 섬 수 사전 조사 | 임시 스크립트(glb 정점 용접·연결 조각 수) | 피벗 굽기 설계 전 메시 구조 확인. 결과는 엔진 로그로 다시 확인 | 측정 |
| 튜닝·비교 캡처 | [`capture_views.py`](scene_d/tools/capture_views.py)(기존) | 패치 변형을 여러 시점에서 찍는 엔진 편집 도구가 없음 | 측정 |
| 회귀 기준 빌드 | 임시 git 작업 트리(3b529c1)에 릴리스 플레이어 복사, 공용 ccache | 기존 빌드로 같은 장면을 찍기 위함. 측정 후 삭제 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`(기존) | 측정 전용 | 측정 |
| 문서용 이미지 | [`scene_d/tools/make_shots_d12.py`](scene_d/tools/make_shots_d12.py)(PIL, 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음 | 문서 |

## 남은 문제

1. **Pivot 바람 정점 비용 +0.47 ms.** 경로 D는 나무 메시 정점이 많다(pine_b 39만, fir 31~33만). 원소를 정점마다 최대 4단계 × 2프레임 돌린다. 후보: 잎 원소의 비틀기를 근경 LOD0에만, LOD1은 2단계까지만 따라가기, 또는 원소별 회전을 컴퓨트로 미리 계산(원소 수 ≪ 정점 수).
2. **피벗 굽기는 메시 위상에 기댄다.** 잎 카드·가지가 따로 떨어진 조각이어야 원소가 된다. 고사리·쐐기풀처럼 한 덩어리로 용접된 메시나 줄기와 가지가 한 조각인 메시는 계층이 없다(기존 바람으로 돌아감). 이런 메시는 정점색이나 UV에 피벗을 굽는 저작 경로(UE Pivot Painter 2 텍스처)가 필요하다.
3. **원경 바람 페이드는 모든 종에 적용된다.** 임포스터가 있는 종은 교차 페이드 시작 거리에서 정지한다. 나무는 37~102 m라 눈에 띄지 않지만, 경로 D 관목은 교차 페이드(8 m)가 임포스터 거리(14 m)에 비해 길어 6 m부터 정지한다. 관목이 흔들리는 범위를 넓히려면 관목 `fade_width_m`을 줄이면 된다(교차 페이드가 짧아지고 메시 비용이 는다). 출하 시점 정지 캡처는 같다.
4. **잎 투과의 하늘빛 항은 화면 공간 가림만 받는다**(확산 AO·하늘 가시도). 수관 안쪽 깊은 잎도 하늘빛을 받아 그늘이 조금 밝아진다. 세기를 0.4로 낮춰 두었다.
5. **중경 알파는 여전히 TAA 디더다.** SDF 알파 킬(IMPOSSIBLE). 가는 바늘잎의 중경 반짝임은 TAA가 푼다.
6. **"사진 착각" 미충족**(D8부터 같은 항목: 안개 가닥 모양, 오두막 형태).
7. **지형 G-Buffer 예산 시험**(D11 남은 문제 7, 이 묶음 범위 밖).
