# 먼바다 FFT 스펙트럼 바다 — 현황, 추가 기능, 전후 비교

## 1. 기존 수면 파이프라인 현황(작업 전)

- 컴포넌트: `WaterSurface`(ECR-G05/G06). 카메라 중심 지오메트리 클립맵 메시(`clipmap_levels`·`clipmap_cell_m`, 지형 클립맵 수학 재사용) + 수평선 스커트. 수면 셰이더는 `shaders/pbr/water_surface.slang` 하나(굴절·Beer-Lambert 흡수·산란·SSR/IBL/평면/RT 반사·해안·파고 포말).
- 파도: `wave_mode` `"gerstner"`(기본, 해석 8파) 또는 `"fft"`(이미 있음). FFT는 256² Radix-2 Compute FFT 3캐스케이드(타일 4λ, 4λ/7.3, 4λ/7.3²), 방향성 JONSWAP 모양 스펙트럼을 CPU에서 만들어 h0로 올리고, 매 프레임 Compute 4디스패치(스펙트럼 → 행 → 열 → resolve)로 변위(Dx,Dy,Dz,Dxz)·기울기(dh/dx,dh/dz,Dxx,Dzz)·라플라시안(코스틱스)을 만든다. 법선은 기울기, 파고 포말은 Jacobian 문턱.
- 없던 것:
  1. 바람 세기·취송 거리(fetch)로 해상 상태를 정하는 길. 스펙트럼 피크와 크기는 `wave_length_m`·`wave_height_m`으로만 정했고 `wind_speed_mps`는 두 모드 모두 쓰지 않았다.
  2. 원경 타일 반복 완화. 캐스케이드 0이 에너지 대부분을 갖고 있어 같은 무늬가 타일(기본 160 m)마다 그대로 반복된다(아래 시험에서 한 타일 떨어진 높이 상관 0.96).
  3. 얕은 물 처리. 수심과 상관없이 같은 진폭이라 물가에서 파도가 해저를 뚫고 모래 섬처럼 비친다(`shots/before_far_cam.jpg` 왼쪽 아래).

## 2. 추가한 기능과 파라미터 (모두 옵트인, 기본값이면 이전과 같은 출력)

| 필드(`WaterSurface`) | 기본 | 내용 |
| --- | --- | --- |
| `wave_spectrum` | `"manual"` | `"manual"` 이전과 같음. `"jonswap"` 바람 세기 U(`wind_speed_mps`)와 `fetch_km`로 Hasselmann(1973) 취송 제한 성장식(ω_p = 22·(g²/(U·F))^(1/3), Hs = 0.0016·√(gF/U²)·U²/g, Pierson-Moskowitz 완전 발달에서 멈춤). `"phillips"` Tessendorf Phillips 스펙트럼, 완전 발달 Hs = 0.21·U²/g. Gerstner 모드·해안 swell·코스틱스도 같은 해상 상태를 쓴다 |
| `fetch_km` | 100 | `"jonswap"` 취송 거리(km). 예: U 8 m/s, F 100 km → λ ≈ 52 m, Hs ≈ 1.29 m |
| `detiling` | 0 | 0~1. FFT 캐스케이드마다 자기 자신을 23°/−31°/17° 회전한 사본과 월드 노이즈로 섞음(분산 보존, 사본의 벡터·Jacobian 텐서는 월드 축으로 되돌림), 캐스케이드 진폭 ±30%, 흰 물결 문턱 ±0.35 변화 |
| `shallow_depth_m` | 0 | 수심이 이보다 얕으면 변위·법선·Jacobian을 줄임(물가 10%). 중간 수심(쇄파대)에서는 감쇠 전 Jacobian이 낮은 마루에 포말을 만들어 바깥 파고 포말과 해안 포말을 잇는다 |

- 구현 위치: `engine/render/pbr/src/water_waves.cpp`(`water::sea_state`), `water_fft.cpp`(스펙트럼·키), `water_pass.cpp`(상수 `ocean`), `shaders/pbr/water_surface.slang`(`fft_sample` 디타일링, `vertex_shallow_factor`, 쇄파대 포말). 스키마 `schemas/yun.scene.schema.json`, 설명 문서 `docs/architecture/03-ecs-and-scene-schema.md` §5, MCP 조정 예 `docs/architecture/05-ai-bridge-and-mcp.md` §2.1.
- 참고 기법(코드는 가져오지 않음, 외부 코드·라이선스 기록 없음): Tessendorf "Simulating Ocean Water"(FFT·Phillips), Hasselmann 외 1973 JONSWAP 성장식, Sea of Thieves 기술 아트(SIGGRAPH 2018)·NVIDIA WaveWorks의 다중 캐스케이드·반복 완화 아이디어, Atlas(GDC 2019)의 얕은 물·해안 처리 아이디어. 과제에 적힌 블로그 글은 공개 검색으로 찾지 못해 내용을 반영하지 않았다.
- 알려진 한계: 얕은 물 판정은 화면 공간 깊이 스냅샷이라 화면 밖 해안은 가장 가까운 화면 가장자리 값을 쓴다. 디타일링 섞임 구간은 두 방향 파도가 겹쳐 보인다(의도된 방향 분산). (처음 작업 때 한계였던 RT 반사 얕은 물 감쇠와 포말 지속은 7절에서 마감했다.)

## 3. 회귀 시험 (`tests/unit/pbr/test_pbr_water_ocean.cpp`)

| 시험 | 수정 전(필드만 있고 동작 없음) | 수정 후 |
| --- | --- | --- |
| 해상 상태: manual 유지, JONSWAP이 바람·fetch로 커지고 PM에서 멈춤, Phillips | 실패(λ 40 m 그대로 등 10건) | 통과 |
| 바람·fetch가 옵트인일 때만 h0·Gerstner·해안 swell을 바꿈, Hs 정규화, 에르미트 | 실패 | 통과 |
| 디타일링: 한 타일(16 m) 떨어진 높이 상관, 높이 RMS 유지, 240 s 루프, 결정성 | 상관 0.959 → 0.959(변화 없음), 실패 | 0.959 → **0.325**, RMS 0.118 → 0.106, 통과 |
| 얕은 물: 수심 0.3~1.5 m 평균 \|y\| 절반 이하, 10.4 m 이상은 2% 이내 | 실패(변화 없음, 표준·Reversed-Z × FFT·Gerstner 4건) | 통과 |

## 4. 전후 캡처 (1920×1080, 릴리스, `--no-validation`)

장면: `ocean_before.yun.scene.json`(FFT, 새 옵션 끔) / `ocean_after.yun.scene.json`(같은 장면 + `wave_spectrum: "jonswap"`, `fetch_km: 120`, `detiling: 1`, `shallow_depth_m: 4`). 외부 에셋 없이 `tools/gen_scene.py`가 만든 완만한 모래 해변(물 위 3%, 물 아래 4% → 수심 25 m)이다.

| 시점 | 전 | 후 |
| --- | --- | --- |
| 해변 눈높이(`beach_cam`) | `shots/before_beach_cam.jpg` | `shots/after_beach_cam.jpg` |
| 해안 45 m 위(`high_cam`) | `shots/before_high_cam.jpg` | `shots/after_high_cam.jpg` |
| 160 m 위 원경(`far_cam`) | `shots/before_far_cam.jpg` | `shots/after_far_cam.jpg` |

타일 반복 자체는 화면 캡처보다 시험의 높이 상관(0.96 → 0.33)이 더 분명한 증거다(높은 시점에서는 픽셀 폭 페이드로 파도 법선이 이미 사라져 반복 무늬가 보이지 않는다).

관찰: 전에는 물가의 파도가 해저를 뚫어 물속에 모래 섬과 들쭉날쭉한 물가선이 생긴다. 후에는 물가로 갈수록 파도가 잦아들고 쇄파대 포말이 바깥 파고 포말과 해안 포말 사이를 잇는다. 원경은 구역마다 파고·흰 물결이 달라진다.

## 5. 성능 (1080p)

측정 조건: RTX 3070 Laptop GPU, 1920×1080, 릴리스, `--no-validation`, MCP `render.profile_frame` 300프레임, 카메라 `high_cam`(수면이 화면 대부분을 덮는 최악 시점). 전·후 장면을 번갈아 4회씩 실행했다(`steps/profile_<before|after>.json`).

배경 부하: 이 PC에서 다른 프로그램이 GPU를 쓰고 있었다. 첫 측정 시도(배경 사용률 50~77%)는 p50 15~18 ms, 수면 패스 2~12 ms로 흔들려 버렸다. 아래 표는 배경 부하가 내려간 뒤(실행 직전 `nvidia-smi` 사용률 대부분 6~25%, 순간적으로 49~96% 표본 몇 개) 다시 잰 값이다.

| 항목 (4회 중앙값, 범위) | 전 (FFT, 새 옵션 끔) | 후 (jonswap + detiling 1 + shallow 4 m) |
| --- | --- | --- |
| 프레임 p95 | **7.80 ms** (7.79~7.80) | **7.72 ms** (7.63~7.74) |
| 프레임 p50 | 5.60 ms (5.59~5.62) | 5.52 ms (5.50~5.56) |
| 수면 그리기 `pbr_water` | 2.14 ms (2.09~2.50) | 2.12 ms (2.08~2.16) |
| FFT Compute 4디스패치 합 | 0.12 ms | 0.12 ms |

- 유휴 FPS 기준 p95 16.67 ms 이하: 전후 모두 충족(약 7.7~7.8 ms). 전후 차이는 측정 흔들림 안이다.
- 옵션별 비용(같은 세션에서 `scene.patch`로 하나씩 끔, 200프레임, 2회): `detiling` 1 → 0이면 `pbr_water` 2.09~2.17 → 1.78~1.85 ms, 즉 **디타일링 약 +0.3 ms**(캐스케이드당 텍스처 조회 2회 추가, 정점·프래그먼트). `shallow_depth_m`은 측정 가능한 비용이 없었다(정점당 깊이 조회 1회, 물가 쪽은 파도가 잦아들어 오히려 SSR 비용이 줄 수 있음). `wave_spectrum`은 h0를 다시 만들 때만 CPU 비용이 있고 프레임 비용은 같다.
- FFT 텍스처 메모리는 이전과 같다(수체당 약 10 MB, FFT 모드에서만).

## 6. JejuOlle(협재 해변 등) 같은 시점 전후 비교 절차 — JejuOlle-PM 수행용

이 작업에서는 JejuOlle 장면을 열지 않았다. 아래는 PM이 시점을 정해 돌릴 절차다.

1. 가정: JejuOlle 장면 파일 `<SCENE>`(예: 협재 해변 장면 `.yun.scene.json`)에 무한 바다 `WaterSurface` 엔티티가 하나 있고, 비교 시점 카메라 엔티티 `<CAMERA>`(씬 id 또는 `Name`)가 있다. 플레이어는 이 변경이 병합된 YunReal 릴리스 빌드(`build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe`).
2. 바다 엔티티 인덱스 `<WATER_INDEX>` 찾기: `scene.inspect`(`query: "watersurface"`) 결과의 순서나 장면 JSON의 `entities` 배열 위치.
3. 단계 파일: `docs/experiments/fft_ocean/jejuolle/steps_before.json`, `steps_after.json`의 `<SCENE>`·`<CAMERA>`·`<WATER_INDEX>`·`<OUT>`(출력 폴더, 장면 폴더 기준)를 바꾼다. after는 `scene.patch`로 `wave_mode: "fft"`, `wave_spectrum: "jonswap"`, `fetch_km: 120`, `detiling: 1`, `shallow_depth_m: 3`을 넣는다(장면 파일은 바꾸지 않음). 이미 `"fft"`라면 before가 FFT 기존 동작, `"gerstner"`라면 before가 Gerstner다. 장면 바람이 다르면 `wind_speed_mps`·`wind_dir_deg`를 장면 값 그대로 두면 된다(jonswap이 그 바람으로 파장·파고를 정함). 파고를 장면 값으로 유지하려면 `wave_spectrum`은 빼고 `detiling`·`shallow_depth_m`만 넣는다.
4. 실행(같은 시점, 번갈아 3회 이상):
   ```powershell
   python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py <steps_before.json> --exe <yunreal_player.exe> --scene <SCENE> --log <OUT>/before_stderr.log --no-validation
   python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py <steps_after.json>  --exe <yunreal_player.exe> --scene <SCENE> --log <OUT>/after_stderr.log  --no-validation
   ```
   결과 JSON(`<OUT>/*.results.json`)의 300프레임 `render.profile_frame`에서 `p95_ms`, 패스 `pbr_water`·`pbr_water_fft_*` GPU 시간을 본다. 측정 전 `nvidia-smi --query-gpu=utilization.gpu --format=csv`로 배경 부하를 기록한다.
5. 판정: 유휴 FPS 기준 p95 ≤ 16.67 ms. 넘으면 먼저 `detiling`을 0으로(프래그먼트·정점 텍스처 조회 절반), 다음 `clipmap_cell_m`을 키워 비교한다.

## 7. 2.5단계 묶음3: 포말 지속, 바람 흰 물결, RT 반사 얕은 물 감쇠

경로 D 폭포 묶음(D11, [`../prompt_to_scene/LOG_D11.md`](../prompt_to_scene/LOG_D11.md))에서 이 바다의 남은 항목 셋을 마감했다. 셋 다 옵트인이고 끄면 비트 동일하다(시험으로 확인).

| 필드(`WaterSurface`) | 기본 | 내용 |
| --- | --- | --- |
| `foam_decay_s` | 0 | > 0이면 FFT resolve가 캐스케이드별 Jacobian 최솟값을 기울기 텍스처(`slope_div.y`)에 쌓고, 매 프레임 exp(−dt/decay)로 1 쪽으로 되돌린다. 마루가 부서진 뒤에도 흰 자국이 수 초 남아 흘러간다. 스펙트럼이 바뀌거나 시계가 0.25 s 넘게 뛰면 초기화한다. 수면 셰이더는 긴 캐스케이드 0·1만 읽고, 디타일 사본은 섞이는 곳에서만 읽는다. FFT 모드 전용(Gerstner는 무시) |
| `whitecaps_from_wind` | false | 흰 물결 문턱을 `wind_speed_mps`에 묶는다. Monahan 흰 물결 면적 W(U) ∝ U^3.41을 따라 문턱 이동 = 0.0625 × log2(W(U)/W(8 m/s)), ±0.4로 자름. 8 m/s에서 0(장면 값 그대로) |
| (`shallow_depth_m`) | | RT 반사 복원 패스(`cs_rt_trace`)도 프래그먼트·SSR과 같은 얕은 물 감쇠를 쓴다. 1절 "알려진 한계"에서 뺐다 |

**성능**(`high_cam`, 수면이 화면 대부분을 덮는 최악 시점, [`steps/bench_b3.json`](steps/bench_b3.json), 300프레임, 번갈아 3회, 배경 GPU 0%, 매 회 `validation_errors` 0):

| 변형 | 회차별 p50 (ms) | 중앙값 | `pbr_water` |
| --- | --- | --- | --- |
| `ocean_after`(새 옵션 끔) | 5.63 / 5.59 / 5.61 | 5.61 | 2.17 |
| + `foam_decay_s` 5 | 5.77 / 5.79 / 5.87 | **5.79(+0.18)** | 2.33(+0.16) |
| + `foam_decay_s` 5 + `whitecaps_from_wind` | 5.78 / 5.85 / 5.87 | 5.85 | 2.35 |

- 첫 구현(3캐스케이드 모두, 디타일 사본도 항상 읽음)은 p50 6.15 ms, `pbr_water` +0.47 ms였다. 긴 캐스케이드 2개(흰 물결은 큰 마루에서만 생김)와 조건부 사본 샘플로 바꿔 +0.16 ms로 줄였다([`../perf_budget/IMPOSSIBLE.md`](../perf_budget/IMPOSSIBLE.md) "2.5단계 묶음3").
- resolve 컴퓨트의 추가 비용(텍스처 읽기·쓰기 1회)은 FFT 4디스패치 합 0.12 ms 안에서 구분되지 않는다.

**화질**([`steps/capture_b3.json`](steps/capture_b3.json), `high_cam`, 1080p): [`../prompt_to_scene/shots/d11_ocean_foam_compare.jpg`](../prompt_to_scene/shots/d11_ocean_foam_compare.jpg)(왼쪽부터 기존, `foam_decay_s` 5 s, 13 m/s 바람 흰 물결 + 포말 지속). 바다 영역 평균 휘도(흰 정도):

| 변형 | 흰 정도 |
| --- | --- |
| 기존(8 m/s) | 0.2279 |
| 포말 지속 5 s | 0.2296 |
| 바람 흰 물결 5 / 8 / 13 m/s | 0.2262 / 0.2241 / 0.2296 |
| 13 m/s + 포말 지속 5 s | 0.2667 |

- 8 m/s 바람 흰 물결은 시험에서 기존과 비트 동일하다. 위 표의 기존 vs 8 m/s 차(0.004)는 실행 사이 흔들림(캡처 시각의 파도 위상)이다. 이 장면에서 바람만 바꾼 변형은 JONSWAP이 파고도 같이 바꾸므로 흰 물결 면적 차가 작다. 포말 지속이 자국을 남기는 쪽이 눈에 띄는 차이를 만든다.
- **계수 맞춤(킬 1건)**: 첫 계수(문턱 이동 0.25 × log2 비, −1.2~0.6)는 13 m/s에서 바다 전체가 우윳빛이 됐다. 파도를 고정하고 문턱을 0.15 → 0.75로 훑으니 흰 정도는 0.15 근처까지 0.215~0.225로 평평하다가 0.30에서 0.255, 0.45에서 0.285, 0.60에서 0.318, 0.75에서 0.368로 곧게 올랐다. 13 m/s(W 비 약 5.2배)가 문턱을 +0.15쯤 올리도록 기울기를 0.0625로, 범위를 ±0.4로 다시 맞췄다. 이 맞춤은 이 장면(choppiness 0.8, 기준 문턱 0.15) 기준이다.
- 시험: `tests/unit/pbr/test_pbr_water_foam_persist.cpp`(포말 지속 양·감쇠, 끄면 비트 동일, Gerstner 무시, 문턱 이동 CPU, 흰 물결 픽셀 4 m/s < 8 m/s, 14 m/s > 8 m/s × 1.25), `tests/unit/rt_gi/test_rt_gi_water.cpp`(RT 반사 얕은 물 감쇠).
