# 경로 D 2단계 (D8): 반사·간접광 + 안개 마감

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D7.md`](LOG_D7.md)(13/14, MCP p50 10.98 ms). 비용 기록: [`../perf_budget/REPORT.md`](../perf_budget/REPORT.md) 6절, 킬한 접근: [`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md).

## 결론 (한 줄)

D7 장면에 엔진 기능 4개(하늘빛 안개 `fog_sky_ambient`, 매끈한 froxel 복원 `fog_smooth_froxels`, 불투명 재질 반사 차폐 `ssr_sky_occlusion`, 수면 SSR 거리 `ssr_max_distance_m`)와 안개 볼륨 재배치를 더해 **실사도 13 → 14/14**(대기 1 → 2)로 올렸다. 비용은 반사 +0.02~0.05 ms(기준 ≤0.5), 안개 +0.08 ms(기준 ≤0.3), 1080p p50 **11.20 / 11.18 ms**(기준 ≤16.67), 검증 오류 0, Debug 전체 시험 760/760이다. "사진으로 착각할 만한가"는 여전히 **아니오**다(아래 "남은 문제").

## 목표와 가드레일 (요청 그대로)

| 가드레일 | 기준 | **D8** | 판정 |
| --- | --- | --- | --- |
| 실사도 | 13 → 14/14 | **14/14** | 충족 |
| 반사 비용 증가 | ≤0.5 ms | 디퍼드 조명 +0.025 / +0.044 ms, 수면 −0.001 / +0.002 ms | 충족 |
| 안개 비용 증가 | ≤0.3 ms | 주입 +0.037 / +0.040, 적용 +0.042 / +0.044, 적분 0 → 합 **+0.079 / +0.084 ms** | 충족 |
| 1080p 프레임 | ≤16.67 ms, 여유 유지 | p50 **11.20 / 11.18 ms**(D7 같은 세션 11.02 / 11.11) | 충족(여유 5.5 ms) |
| FLIP ≤0.05 | 회귀 | 새 빌드에서 D7을 다시 찍으면 기존 빌드 캡처와 **2.4e-6 / 1.2e-6** | 충족(아래 해석) |
| 검증 오류 0 | | `validation_errors: 0`, 레이어 로드 확인 | 충족 |
| 기존 시험 통과 | | Debug 전체 760/760, 엔진 코드 경고 0 | 충족 |

(두 값은 플레이어 시점 / review_cam.)

**FLIP 해석**: 이번 작업은 의도적으로 화면을 바꾼다(산기슭 안개, 지붕 반사, 호수 반사). 그래서 D8과 D7의 FLIP은 0.13~0.22로 0.05를 넘는다(아래 "화질"). 0.05는 D7과 같은 방식인 **회귀 가드레일**로 적용했다. 새 필드를 모두 끈 D7 장면을 새 빌드로 찍은 캡처가 기존 빌드 캡처와 같은지 본다(2.4e-6 / 1.2e-6, 사실상 비트 동일). 의도한 변화가 어느 기능에서 왔는지는 기능별로 하나씩 켠 캡처로 나눠 적었다. 이 해석은 오너 재검토 대상이다.

## 진단: D7의 대기 1점과 반사 문제의 원인

| 증상(LOG_D5·D7 "남은 문제") | 원인 | 이번 대응 |
| --- | --- | --- |
| 산기슭 흰 계곡 안개가 서지 않음 | froxel 안개의 주변광이 상수(`1/4π` × 고정 색)로, 실제 노을 하늘 복사보다 한 자릿수 이상 어두웠다. 그늘 쪽 사면에서 안개가 공기원근보다 어두운 회색 얼룩이 된다 | Sky-SH로 하늘빛 주변광(`fog_sky_ambient`) |
| 엷은 안개 가장자리가 계단 | froxel 160×90은 1080p에서 12 px 칸. 삼선형 복원의 칸 경계가 보인다 | B-스플라인 복원(`fog_smooth_froxels`). 프레임마다 흔들기는 킬(IMPOSSIBLE) |
| 지붕 윗면 흰 반사, 밝게 뜬 자갈 | 불투명 재질의 IBL 스페큘러가 머리 위 수관을 모르고 노을 하늘 prefilter를 그대로 비춘다 | 화면 공간 반사 차폐(`ssr_sky_occlusion`) |
| 호수에 건너편 산 대신 하늘이 비침 | 수면 SSR 광선 길이가 far/4로 고정이라 호수 건너편(약 1.4 km)에 닿지 못했다 | `WaterSurface.ssr_max_distance_m` |

## 엔진 변경

자세한 설명은 [`03-ecs-and-scene-schema.md`](../../architecture/03-ecs-and-scene-schema.md)("국소 안개", "불투명 재질 반사 차폐", "수면 반사")에 있다.

1. **`PostProcessVolume.fog_sky_ambient`**(0~16, 기본 0)
   - 안개 주입이 IBL의 Sky-SH(L2 9계수) 버퍼를 읽는다.
   - 위상 함수로 접은 SH(차수 l에 `g^l`)를 시선 방향으로 평가해 전역·국소 안개의 주변광으로 쓴다.
   - 동적 하늘이 없으면 이전 주변광을 쓴다. 이때 빈 대체 버퍼를 묶는다.
2. **`PostProcessVolume.fog_smooth_froxels`**(기본 `false`): 적용 패스가 froxel 볼륨을 3차 B-스플라인(삼선형 탭 4개)으로 읽는다.
3. **`PostProcessVolume.ssr_sky_occlusion`**(0~1, 기본 0)
   - 디퍼드 조명이 반사 방향으로 깊이 버퍼를 16단계 행진한다.
   - 가리는 픽셀이 있으면 하늘 prefilter 대신 그 픽셀의 알베도 × 주변광을 섞는다.
   - 반투과 잎(`rm.a` < 0.99)과 러프니스 0.85 이상은 제외한다.
4. **`WaterSurface.ssr_max_distance_m`**(기본 0 = far/4): 수면 SSR의 최대 행진 길이다.

네 필드 모두 기본값이면 이전과 비트 동일하다. 스키마·메타는 flecs 멤버(`world.cpp`), `.d.ts`(`dts_generator.cpp`, `sdk/ts/yunreal.d.ts`), `yun.scene.schema.json`(`WaterSurface`)에 반영했다.

## 장면 변경 (D7 → D8)

장면 [`forest_cabin_d8.yun.scene.json`](scene_d/forest_cabin_d8.yun.scene.json)은 [`scene_d/steps/scene_d8.json`](scene_d/steps/scene_d8.json)(MCP `scene.load` → `scene.patch` → `scene.save`)으로 D7에서 만들었다.

| 무엇 | D7 | D8 | 이유 |
| --- | --- | --- | --- |
| `PostProcessVolume.fog_sky_ambient` / `fog_smooth_froxels` / `ssr_sky_occlusion` | 없음 | 1 / true / 1 | 새 기능 |
| `PostProcessVolume.fog_density`(전역) | 0.0012 | 0.0004 | 하늘빛 주변광이 밝아져 같은 밀도면 전체가 뿌옇게 뜬다 |
| 호수 `WaterSurface.ssr_max_distance_m` | 0(=far/4) | 4000 | 호수 건너편 산기슭까지 반사 광선이 닿게 |
| `fog_lake_mist` 밀도 | 0.008 | 0.003 | 위와 같은 이유로 낮춤 |
| `fog_chimney_smoke` 밀도 | 1.6 | 0.5 | 하늘빛을 받아 흰 연기가 되도록 맞춤 |
| `fog_far_shore`(건너편 물가 상자, 밀도 0.009) | 있음 | 삭제 | 아래 계곡 볼륨으로 대체 |
| `fog_valley_low`(상자, 500×70×1400 m, 밀도 0.02, 노이즈 60 m) | 없음 | 추가 | 건너편 산기슭 아래 계곡 안개 |
| `fog_wisp_a`~`e`(타원체, 두께 40 m, 길이 400~700 m, 기울기 −12~18°, 밀도 0.02) | 없음 | 추가 | 시안의 사면에 걸린 흰 안개 가닥 5개(높이 120~390 m) |

국소 안개 볼륨은 5개에서 10개가 됐고, 엔진 한도(`kMaxLocalFogVolumes` 10)를 넘지 않는다.

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, D7과 번갈아 3회, 설정 [`../perf_budget/steps/bench_pathd_d8.json`](../perf_budget/steps/bench_pathd_d8.json), 배경 GPU 0%, 매 회 `validation_errors` 0):

| 앵글 | D7 회차별 p50 (ms) | D7 중앙값 | D8 회차별 p50 (ms) | **D8 중앙값** | GPU D7 → D8 |
| --- | --- | --- | --- | --- | --- |
| 플레이어 시점 | 11.02 / 10.97 / 11.05 | 11.02 | 11.29 / 11.20 / 11.10 | **11.20** | 9.85 → 10.02 |
| review_cam | 11.11 / 11.19 / 11.03 | 11.11 | 11.18 / 11.24 / 11.13 | **11.18** | 9.96 → 10.11 |

패스별(3회 중앙값, ms, 플레이어 / review_cam):

| 패스 | D7 | D8 | 증가 |
| --- | --- | --- | --- |
| `pbr_deferred_lighting`(반사 차폐) | 1.071 / 1.061 | 1.096 / 1.105 | +0.025 / +0.044 |
| `pbr_water`(SSR 거리) | 0.043 / 0.050 | 0.042 / 0.052 | −0.001 / +0.002 |
| `PostFx_VolumetricFogInject`(하늘 SH) | 0.101 / 0.100 | 0.138 / 0.140 | +0.037 / +0.040 |
| `PostFx_VolumetricFogIntegrate` | 0.036 / 0.036 | 0.036 / 0.036 | 0 |
| `PostFx_VolumetricFogApply`(B-스플라인) | 0.100 / 0.101 | 0.142 / 0.145 | +0.042 / +0.044 |

- GPU 증가(+0.17 / +0.15 ms) 중 위 패스 합은 +0.10 / +0.13 ms다. 나머지는 `foliage_gbuffer`(4.23 → 4.26 ms)처럼 장면이 같은 패스의 회차 간 흔들림이다.
- **벽시계 측정**(`scene_d/tools/bench.ps1`, 960−60프레임 ÷ 900)은 이번 세션에서 쓸 수 없었다. 로딩 시간(60프레임 실행의 벽시계)이 회차마다 25~35 s로 흔들려, 차이를 900으로 나눈 프레임 시간이 6.4~11.9 ms로 GPU 시간(10 ms)보다 작게 나오기도 했다. 판정은 MCP p50으로 했다.

## 화질 (FLIP)

- 캡처 조건은 D7과 같다. 바람을 끄고(`WindSettings.enabled false`) 캡처마다 새 플레이어를 띄워 48프레임째를 찍었다. 같은 프로세스에서 여러 시점을 찍을 때는 시점 순서도 맞췄다(순서가 다르면 TAA 지터 위상이 달라 같은 장면도 FLIP 0.065가 나온다).
- **회귀**: 새 빌드로 D7을 찍으면 기존 빌드 캡처와 2.4e-6 / 1.2e-6이다. 새 필드의 기본값은 화면을 바꾸지 않는다.
- **D8 vs D7**(의도한 변화): 플레이어 0.156, review_cam 0.151, 호수 0.225, 오두막 0.127.
- **기능별 몫**(review_cam 기준 D7 대비, 하나씩 켬):
  - 안개(하늘빛 주변광 + 볼륨 재배치): 0.124
  - 반사 차폐: 0.054(잎 제외 전 0.062)
  - 수면 SSR 거리: 0.006
- 반사 차폐가 바꾸는 곳은 지붕 윗면, 자갈길, 하층 관목·고사리의 반질한 잎이다. 수관 아래라 하늘 반사가 사라지고 어두워진다. 하층 잎이 어두워지는 것은 의도한 효과(머리 위가 막힌 곳은 하늘을 비추지 않음)로 판단해 유지했다.

## (d) 사실감 채점 (시안 대비, 같은 체크리스트, 에이전트 채점, 오너 재검토 대상)

비교 이미지(왼쪽 D7, 오른쪽 D8, 바람 끔):

- review_cam: [`d8_review_cam_compare.jpg`](shots/d8_review_cam_compare.jpg)
- 플레이어 시점: [`d8_player_compare.jpg`](shots/d8_player_compare.jpg)
- 호수: [`d8_lake_compare.jpg`](shots/d8_lake_compare.jpg)
- 오두막: [`d8_cabin_compare.jpg`](shots/d8_cabin_compare.jpg)
- 항목 시트(시안 | D7 | D8): [`d8_item2.jpg`](shots/d8_item2.jpg), [`d8_item5.jpg`](shots/d8_item5.jpg)
- D8 리뷰 앵글 원본: [`d8_final_close_1080p.jpg`](shots/d8_final_close_1080p.jpg)

| 항목 | D7 | **D8** | D8 근거 |
| --- | --- | --- | --- |
| 1. 구도·실루엣 | 2 | 2 | 같다 |
| 2. 재질 디테일 | 2 | 2 | 지붕 윗면이 흰 하늘 반사에서 수관을 비춘 어두운 금속판이 되어 시안의 어두운 지붕에 가까워졌다. 자갈길도 덜 떠 보인다(점수는 이미 2) |
| 3. 식생 | 2 | 2 | 같다. 하층 잎의 하늘 반사 광택이 줄었다 |
| 4. 조명 | 2 | 2 | 노을 역광과 긴 그림자가 같다. 하늘빛 안개가 노을 쪽은 금빛, 반대쪽은 푸르게 물든다 |
| 5. 대기 | 1 | **2** | 산 사면에 흰 안개 가닥이 걸리고, 계곡 바닥 안개가 산기슭을 덮는다. 굴뚝 연기가 하늘빛 회색 덩어리에서 흰 연기 꼬리가 됐다. 시안의 핵심 대기(어두운 사면 앞 흰 안개)가 리뷰 앵글에 선다 |
| 6. 접지 | 2 | 2 | 같다 |
| 7. 무결함 | 2 | 2 | 안개 가장자리 froxel 계단은 B-스플라인으로 사라졌다. 호수 반사의 아래 끝(반사 광선이 닿고 못 닿는 경계)에 잔 점이 조금 보인다(호수 시점 확대에서만, 리뷰 앵글 밖) |
| **합계** | **13** | **14** | |

**"사진으로 착각할 만한가": 아니오.**

- 1080p 원본에서는 안개 가닥이 사진보다 균일하고 둥글다. 타원체 5개의 가장자리가 부드러운 덩어리로 읽히고, 시안처럼 사면을 따라 찢어진 가는 가닥은 아니다.
- 오두막은 레시피 메시라 형태가 기계적이다(D5부터 같음).

헌장 (d)의 충족 조건은 "12점 이상 + 사진 착각 예"다. 점수는 14/14가 됐지만 (d)는 여전히 미충족으로 적는다.

## 기준 충족 여부 (D7 → D8)

| 기준 | D7 | **D8** | D8 근거 |
| --- | --- | --- | --- |
| (a) 무인·시간 | 충족 | **충족** | 사람 개입 0건. 약 3시간(에셋 준비·빌드 포함): 진단 → 기능 4개 구현·회귀 시험 → 장면 튜닝 → 측정·검증·문서 |
| (b) 걸어 다님 | 충족(변경 없음) | **충족(변경 없음)** | 이동·충돌·지형은 D7과 같다. 바뀐 것은 안개·반사 표현뿐이라 창 모드 WASD는 다시 돌리지 않았다 |
| (c) 60 FPS 초과 | 충족(11.14 ms) | **충족(MCP p50 11.20 ms, 약 89 FPS)** | 위 "프레임 시간" |
| (d) 사실감 | 13/14 | **14/14, 사진 착각 아니오** | 위 채점표 |
| (e) 검증 오류 0 | 충족 | **충족(레이어 로드 확인)** | `VK_LOADER_DEBUG=layer`로 D8 헤드리스 1080p 240프레임. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄 2개(인스턴스·디바이스), Validation/VUID 0줄, `validation_errors: 0`, `validation_layer_active: true` |

## 회귀 시험

- `test_postfx_local_fog.cpp`
  - "sky-lit fog takes the dynamic sky's colour and brightness from the Sky-SH": 분홍 상수 SH를 올리고 확인한다.
    - 하늘 없으면 이전과 같다.
    - 켜면 R > 2.5×B이고 이전보다 4배 이상 밝다.
    - 전역 안개도 하늘빛을 받는다.
  - "smooth froxel reconstruction softens the volume edge and keeps the fog level": 볼륨 안 밝기는 10% 안, 이웃 픽셀 최대 단차는 줄고, 끄면 삼선형과 같다.
- `test_pbr_layering.cpp` "ssr_sky_occlusion: a glossy floor reflects the wall standing on it, not the sky"
  - 0이면 비트 동일이다.
  - 벽 앞 바닥은 0.9배 미만으로 어두워지고, 벽 자체는 ±1%다.
  - 비유한 값 0, 검증 오류 0.
- `test_pbr_water_reflection.cpp` "Water ssr_max_distance_m lets SSR reach a cliff past a quarter of the far plane"
  - 기본값과 명시 40 m(far 160의 1/4)는 비트 동일이다.
  - 기본은 먼 절벽에 닿지 못해 IBL과 같고, 400 m는 절벽을 비춰 1.5배 이상 다르다.
- Debug 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **760/760 통과**, 엔진 코드 경고 0.
  - 첫 실행에서는 스크립트 시험 32개가 `sdk/ts/node_modules`가 없어(새 작업 공간) 실패했다.
  - `npm ci` 뒤 `ctest --rerun-failed`로 32/32 통과했다. 엔진 변경과는 무관하다.

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 받기·B 카드 생성·가져오기는 docs/experiments/cheap_fake_rendering/tools/prepare_path_d.ps1 와 LOG_D4 "파이프라인" 순서
. .\scripts\vulkan_env.ps1
$D = "docs/experiments/prompt_to_scene/scene_d"
# D7 장면 생성(LOG_D7 재현) 뒤 D8 장면 생성(MCP 단계: D7 로드 → scene.patch → 저장)
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/scene_d8.json" --scene "$D/forest_cabin_d7.yun.scene.json" --log "$D/out/scene_d8_stderr.log"
# MCP 측정(D7과 번갈아 3회)
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/perf_budget/steps/bench_pathd_d8.json --runs 3
# 문서 이미지(캡처 폴더에 d7_/d8_ 시점별 lit.png)
python -P "$D/tools/make_shots_d8.py" <capture_dir>
```

## 사람이 손댄 지점

- **0건**. 진단, 기능 설계·구현·회귀 시험, 장면 패치, 측정, 채점을 모두 에이전트가 했다.
- (d) 채점과 FLIP 해석은 에이전트 판단이며 오너 재검토 대상이다.

## 우회 (엔진 밖 도구) 목록

가공 코드(장면 데이터·에셋을 만드는 Python 등)는 **0건**이다. D8 장면은 MCP `scene.patch`로 만들었다.

| 무엇 | 도구 | 왜 엔진이 아닌가 | 성격 |
| --- | --- | --- | --- |
| 튜닝용 캡처 | 임시 스크립트(MCP 단계 JSON을 만들어 `mcp_run.py`로 `scene.patch` + `render.capture_aov`, 커밋하지 않음) | 패치 변형을 여러 시점에서 찍는 엔진 편집 도구가 없음. 장면 데이터는 만들지 않음 | 측정 |
| 측정 | `cheap_fake_rendering/tools/mcp_bench.py`, `scene_d/tools/bench.ps1`(기존) | 측정 전용 | 측정 |
| 문서용 이미지 | [`scene_d/tools/make_shots_d8.py`](scene_d/tools/make_shots_d8.py)(PIL, 캡처 나란히 붙이기·자르기) | 엔진에 이미지 합성 도구 없음. 장면과 무관 | 문서 |
| 에셋 원본 | `tools/fetch_assets.ps1`, `prepare_path_d.ps1`(기존, 수정 없음) | D7과 같은 에셋 준비 | 전송 |

## 남은 문제

1. **"사진 착각"에 닿지 않음.**
   - 안개 가닥이 타원체 덩어리로 읽힌다. 사면을 따라 찢어진 가는 가닥은 froxel 해상도(160×90×64)와 볼륨 10개 한도로는 어렵다.
   - 후보: 원경 안개 전용 고해상도 레이마칭, 또는 사면 높이장에 붙는 2D 안개 카드.
   - 오두막의 기계적 형태(에셋 한계)는 그대로다.
2. **호수 반사 아래 끝의 잔 점.** 48단계 SSR을 4 km로 늘리면 단계 간격이 커서, 닿고 못 닿는 경계에 점이 생긴다. 후보: 거리별 단계 수, 계층 깊이(Hi-Z) 행진.
3. **반사 차폐는 화면 공간이다.** 화면 밖 가리개(카메라 뒤 수관)는 모르고 하늘로 돌아간다. 국소 반사 프로브가 없어서다(D5부터의 한계).
4. **FLIP 해석.** 의도한 화면 변화는 D7 대비 0.13~0.22라, "FLIP ≤0.05"를 D7 대비로 읽으면 이 작업 자체가 성립하지 않는다. 회귀 가드레일(기본값 비트 동일)로 적용했다. 다르게 읽어야 한다면 오너 판단이 필요하다.
5. **벽시계 측정 불안정.** 이번 세션은 로딩 시간 흔들림이 커서 `bench.ps1`로 판정하지 못했다. MCP p50으로 판정했다.
