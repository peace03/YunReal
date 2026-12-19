# Phase B 묶음 3 (항목 181): 통합 동적 날씨 컨트롤러 + GPU 날씨 입자

- 기준 엔진: `origin/main` `2bf2d6f`. 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4.
- 장면: 경로 D D12(`docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json`, 노을 18.2 h 숲 오두막). 에셋은 `assets.lock`/URL로 LOG_D4..D12 체인을 다시 돌려 작업 트리 밖에 받고 정션으로 연결했다(측정 뒤 삭제).
- 도구: [`tools/`](tools/), 단계 파일: [`steps/`](steps/), 수치: [`results/`](results/), 캡처·그래프: [`shots/`](shots/). 원시 캡처·로그는 `out/`(git 제외).
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `2bf2d6f` 릴리스 플레이어.

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| 1. 날씨 상태·동기화 | **완료** | `Weather` 컴포넌트 한 값(`state` 맑음/안개/비/강풍/폭풍 × `intensity` 0~1, `transition_s` 선형 전환)이 하늘 LUT·구름·해, 프록셀 안개 밀도, 피벗 바람, FFT 바다(진폭·흰 물결·초피니스), 땅 젖음·웅덩이·빗방울 파문, `proc:` 비·바람 DSP를 함께 움직인다. 젖음은 늦게 따라온다(젖기 30 s, 마르기 120 s) |
| 2. GPU 날씨 입자 | **완료** | 고정 예산 비 32768 + 안개 티끌 8192 + 낙엽 1536개, 카메라 중심 재순환 상자, Compute 1회 + 드로 1회. **GPU 0.036 ms**(비·폭풍, simulate 0.009 + draw 0.027) |
| 3. MCP·테스트 | **완료** | `weather.set`(전환 시간 포함)/`weather.get`. 헤드리스 테스트: `yr_core_ecs_tests "[weather]"` 6건, `yr_runtime_tests "[phase-b3]"` 2건, `yr_pbr_tests "[weather]"` 1건 |

가드레일:
- **맑음 기본값 = 비트 동일**: 기준 `2bf2d6f` 대비 경로 D 플레이어·review_cam 1080p 48프레임 캡처 차이 **0픽셀**. 같은 패치로 맑음 `Weather`를 넣어도 0픽셀(아래 1절).
- **1080p p50 ≤ 15.0 ms**: 날씨별 최대 **14.88 ms**(폭풍). 날씨 비용은 기준 대비 **+0.09~+0.44 ms**(목표 0.5 ms 이하, 2절).
- **P99 스파이크 없음**: `scripts/perf_gate.py scripts/perf_budgets/pathd_weather.json --runs 3` **5건 모두 통과**(날씨 p99 14.47~15.92 ms, p99/p50 1.08~1.16, `weather.set` 직후 새 파이프라인 0, 3절).
- **검증 오류 0**: 검증 레이어를 켠 캡처 세션 로그에 오류 0줄, 런타임 날씨 테스트가 `validation_error_count() == 0`을 확인한다.
- **테스트 회귀 없음**: 전체 821건 중 실패는 기존부터 실패하던 지형 G-Buffer 2.0 ms 예산 테스트 1건(4절).
- **MS1 3장면**: PM 승인으로 생략(IMPOSSIBLE.md). `Weather`가 없는 장면은 소비자 코드가 모두 건너뛰므로 경로 D 비트 동일로 대신한다.

## 1. 날씨 상태와 기존 자산 동기화

### 설계
- `ecs::Weather`(장면 컴포넌트, 스키마·d.ts 포함): 목표 `state`·`intensity`·`transition_s`·`particles`·`particle_density`·`enabled`와 실시간 가중치 `fog`·`rain`·`wind`·`wetness`. 매 시뮬레이션 스텝 `advance_weather`가 가중치를 목표로 선형으로 옮긴다(`transition_s` 0 = 즉시).
- **비파괴 적용**: 소비자마다 저작 컴포넌트의 **프레임 복사본**에 `apply_weather`를 적용한다. 저작 값은 바뀌지 않으므로 맑음으로 돌아오면 원래 장면 그대로다. `Weather`가 없거나 가중치가 모두 0이면 `frame_weather`가 없어 어떤 소비자도 값을 건드리지 않는다(비트 동일의 근거).
- 소비자와 매핑(자세한 식은 `docs/architecture/03-ecs-and-scene-schema.md` "동적 날씨"):
  - 하늘(`SkyAtmosphere` 복사본): 구름 덮임·층운화·밀도·구름 바람, 미 산란, 하늘 밝기, 하늘 해 세기. 구름 주변광은 비·안개만큼 천정 파랑에서 회색 다중 산란광으로(`PostFxSettings::cloud_overcast`).
  - 해(`DirectionalLight` 조도), 볼류메트릭 안개(`fog_density`·높이 감쇠), 식생 바람(`WindSettings`: 세기·돌풍·스크롤, 꺼진 장면도 켬), 젖음(`SurfaceWetness`: 젖음·웅덩이·`rain_intensity`).
  - FFT 바다: h0를 다시 만들지 않고 Hs 비를 GPU 스펙트럼 진폭(`WaterFftConstantsGpu.weather.x`, 48 B)과 Gerstner 파고에 곱한다. 흰 물결 문턱은 날씨 바람으로, 초피니스는 올린다(이유와 h0 재생성 12 ms 측정은 IMPOSSIBLE.md).
  - 소리: 앰비언스 파라미터 `weather.rain/.wind/.fog/.wetness`를 **값이 바뀔 때만** 오디오 스레드 명령으로 보낸다(정착 후 스텝당 트래픽 0). 오디오 수집이 같은 `apply_weather`로 바람·젖음·바다 바람을 적용해 `proc:wind`·`proc:rain`·`proc:waves`가 날씨를 따른다. 오디오 스레드 쪽은 손대지 않고 기존 명령 API(`AudioEngine::set_ambience_parameter`)만 쓴다(audio_2026 스레드 규칙 그대로). `weather.set {audio_beds: true}`는 `proc:rain`·`proc:wind` 앰비언트 침대를 없을 때만 추가한다.

### 비트 동일 확인 ([`results/bit_identity.json`](results/bit_identity.json), `tools/bit_identity.py`)
`render.capture_aov`(lit, 1920×1080, 48프레임), 기준 `2bf2d6f` 플레이어 vs 이 항목 플레이어:

| 비교 | player | review_cam |
| :--- | ---: | ---: |
| 날씨 없음 | 0픽셀 | 0픽셀 |
| 빈 엔티티 패치 vs 빈 엔티티 패치 | 0픽셀 | 0픽셀 |
| 빈 엔티티 패치(기준) vs 맑음 `Weather` 패치(새) | 0픽셀 | 0픽셀 |

참고: 처음 "패치 없음(기준) vs 맑음 `Weather` 패치(새)"를 비교했을 때는 4595픽셀이 달랐다. `scene.patch`가 장면을 다시 만들면서 시뮬레이션·TAA 위상이 바뀐 것이 원인이었다. 같은 패치를 양쪽에 걸면 0픽셀이다.

### 시각 결과 (shots)
- [`shots/weather_states_player.jpg`](shots/weather_states_player.jpg), [`shots/weather_states_review_cam.jpg`](shots/weather_states_review_cam.jpg): 맑음/비/안개/강풍/폭풍(`weather.set` 전환 0 s 뒤 48프레임).
- [`shots/rain_streaks_review_cam_crop.jpg`](shots/rain_streaks_review_cam_crop.jpg): 1:1 크롭, 빗줄기와 흐린 하늘.
- [`shots/weather_rain_intensity_strip.jpg`](shots/weather_rain_intensity_strip.jpg): 비 0/25/50/75/100%. 하늘·해·빗줄기가 매끄럽게 이어진다.
- 시각 조정 이력(첫 캡처 → 고친 점):
  1. 비·폭풍에서 하늘이 오히려 진한 파랑이 됐다. 덮임 0.97의 구름 아랫면이 천정 하늘색 주변광을 받았기 때문이다. 구름 주변광 회색화(`cloud_overcast`)를 넣었다.
  2. 비가 금빛 안개처럼 보였다. 노을 해가 미 산란을 그대로 비췄다. 비의 미 배율을 ×4 → ×2로 낮추고, 하늘 해 세기를 ×(1 − 0.6·rain)로 줄였다.
  3. 빗줄기가 거의 보이지 않았다(서브픽셀 알파 0.01 미만). 제곱근 감쇠와 알파 0.35로 바꿨다.
  4. 강풍 세기를 저작 값의 4배 넘게 올리면 식생 비용이 +0.8 ms였다. 약 1.9배로 제한했다(2절, IMPOSSIBLE.md).
- 알려진 시각 한계: 잎·풀은 젖지 않는다(`SurfaceWetness`는 지형·메시만). 굴뚝 연기 VFX는 바람을 모른다. FFT 바다는 파장이 그대로이고 높이만 커진다(IMPOSSIBLE.md).

## 2. 비용 (1080p, 경로 D D12 플레이어 카메라)

### p50 ([`results/weather_p50.json`](results/weather_p50.json), `tools/weather_perf.py`, [`shots/weather_p50_1080p.png`](shots/weather_p50_1080p.png))
세션마다 새 `yunreal_player --mcp`(검증 끔), `scene.load` → (`weather.set` 전환 0 s) → 600프레임 예열(노트북 GPU 클럭 상승) → 300프레임. 6개 변형을 한 회차 안에서 번갈아 3회, 중앙값.

| 변형 | p50 (3회) | 중앙값 | 기준 대비 | p99 중앙값 | 측정 중 새 파이프라인 |
| :--- | :--- | ---: | ---: | ---: | ---: |
| 기준 `2bf2d6f` 맑음 | 14.44 / 14.44 / 14.41 | 14.44 | — | 17.85 | 0 |
| 맑음 | 14.53 / 14.60 / 14.51 | 14.53 | +0.09 | 19.04 | 0 |
| 비 | 14.63 / 14.59 / 14.63 | 14.63 | +0.19 | 18.03 | 0 |
| 안개 | 14.60 / 14.08 / 14.56 | 14.56 | +0.12 | 18.49 | 0 |
| 강풍 | 14.88 / 14.82 / 14.85 | 14.85 | +0.41 | 18.27 | 0 |
| 폭풍 | 14.77 / 14.90 / 14.88 | 14.88 | +0.44 | 16.86 | 0 |

- 이날 기기의 절대값은 묶음 2의 13.21 ms보다 약 1.2 ms 높았다(기준 플레이어도 14.44 ms, GPU 55 °C 부근). 비교는 같은 회차 안의 차이로 읽는다.
- 맑음의 +0.09 ms는 이미지가 비트 동일이므로 할 일은 같다. 회차 간 잡음 범위(같은 변형 안 0.03~0.5 ms)다.
- 날씨 입자 패스(GPU 타임스탬프 중앙값): 비·폭풍 simulate 0.009~0.015 + draw 0.027 ms, 안개 0.010 + 0.015, 강풍(낙엽만) 0.008 + 0.011 ms. 구름 그림자 맵·물은 날씨와 무관하게 0.08·0.04 ms로 같다.
- **날씨 비용의 대부분은 입자가 아니라 식생 바람**이다. 같은 세션 `scene.patch` 실험에서 식생 G-Buffer는 흔들림 세기에 비례해 늘었고(0.6 → 1.1: p50 +0.28 ms, 2.64: +0.79 ms), 돌풍 세기·스크롤은 비용이 없었다([`results/wind_probe.json`](results/wind_probe.json), [`results/wind_probe_split.json`](results/wind_probe_split.json)). 처음 식(폭풍 세기 2.64)에서는 폭풍 +0.8 ms라 예산을 넘었다([`results/weather_p50_before_wind_cap.json`](results/weather_p50_before_wind_cap.json)). 2.5배 식(1.52)에서도 +0.5 ms 근처였다([`results/weather_p50_wind_2_5x.json`](results/weather_p50_wind_2_5x.json)). 지금 식(1.12)에서 +0.44 ms다.
- 프레임당 힙 할당 p50: 맑음 6351 → 날씨 6448(+97). 두 RDG 패스 등록(패스 이름·콜백) 몫으로 본다. 게이트 상한 9000 안이다.

### FFT h0 재생성 비용(킬 근거)
`yr_pbr_tests "[.weather_h0_bench]"`(릴리스, 12회): `build_fft_h0` **최소 10.6 / 중앙값 12.0 / 최대 14.0 ms**. 여기에 업로드 3 MB가 더해진다. 전환 중에는 스텝마다 바뀌므로 채택하지 않았다.

## 3. P99 게이트 (`scripts/perf_gate.py scripts/perf_budgets/pathd_weather.json --runs 3`)
예산(경로 D 플레이어 기준과 같음): p50 ≤ 15.0 ms, p99 ≤ 25.0 ms, p99/p50 ≤ 1.8, 힙 p99 ≤ 9000, 측정 중 새 파이프라인 0, 첫 30프레임 파이프라인 0·최대 100 ms. 첫 사용 검사는 `weather.set` 직후 프레임부터 재므로 입자 파이프라인을 호출 시점에 미리 만드는지도 확인한다.

**결과: 5건 모두 통과(종료 코드 0)**, 3회 중앙값([`results/perf_gate/pass_summary.json`](results/perf_gate/pass_summary.json), [`results/perf_gate/pass_stdout.txt`](results/perf_gate/pass_stdout.txt)):

| 케이스 | p50 | p99 | p99/p50 | max | 힙 p99 | 측정 중 새 파이프라인 | 첫 30프레임 파이프라인 / 최대 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | :--- |
| 맑음 | 13.33 | 15.93 | 1.20 | 23.40 | 6638 | 0 | 0 / 31.7 ms |
| 비 | 13.59 | 15.92 | 1.13 | 16.07 | 6732 | 0 | 0 / 31.2 ms |
| 안개 | 13.19 | 14.47 | 1.10 | 15.15 | 6732 | 0 | 0 / 30.8 ms |
| 폭풍 | 13.56 | 14.47 | 1.08 | 16.13 | 6735 | 0 | 0 / 31.5 ms |
| 폭풍 review_cam | 13.82 | 15.80 | 1.16 | 19.48 | 6735 | 0 | 0 / 34.2 ms |

- 게이트 시점 기기 상태가 2절보다 조용해 절대값이 약 1 ms 낮다(맑음 13.33 ms, 묶음 2의 13.21 ms와 같은 수준). 날씨 케이스의 P99는 맑음 이하다. 회차별 최대값에 44~49 ms 한 번씩(맑음 r1, 폭풍 review_cam r2)이 있었지만 중앙값 max는 예산 안이다. 맑음에서도 나왔으므로 날씨와 무관한 기기 잡음으로 본다.
- 첫 사용: `weather.set` 직후 30프레임에 새 파이프라인 0(입자 PSO를 호출 시점에 만듦), 최대 프레임은 맑음과 같은 31 ms 안팎.
- 처음 바람 식(폭풍 세기 2.64)으로 돌린 중단본에서는 폭풍 p99 30.13 ms(r2)가 나왔다([`results/perf_gate_before_wind_cap.txt`](results/perf_gate_before_wind_cap.txt)). 바람 세기를 제한한 뒤에는 폭풍 p99가 14.47 ms다.

## 4. 테스트
- `scripts/build.ps1 -Preset windows-msvc-debug -Test`: 821건 중 실패 33건이었다.
  - 31건: 이 작업 트리에 `sdk/ts/node_modules`(tsc·esbuild)가 없어서 실패했다(환경). `npm ci` 뒤 다시 돌려 전부 통과했다. 날씨 타입이 들어간 `D1: generated SDK d.ts matches sdk/ts/yunreal.d.ts`와 `tsc --noEmit`도 포함된다.
  - 1건: `GPU FFT butterfly`·`FFT spectrum -> FFT -> resolve` 시험이 FFT 상수를 직접 32 B로 올리고 있었다(이 항목에서 48 B로 늘림). 시험 도우미를 48 B(`weather` = (1, 0, 0, 0))로 고쳤고, 물·FFT·바다 시험 43건이 모두 통과한다.
  - 1건: `Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU`. 기존부터 실패하던 테스트다(과제 명세).
- 새 테스트:
  - `yr_core_ecs_tests`: 상태 목표, 선형 전환·즉시 전환, 젖음 지연(젖기 30 s/마르기 120 s), 맑음 비트 동일(모든 소비자 컴포넌트를 바이트 비교), 방향 검사(하늘·해·안개·바람·젖음·바다), 코덱 왕복 + 스키마 필드.
  - `yr_runtime_tests "[phase-b3]"`: 정착한 맑음 = 날씨 없음(이미지 동일, 날씨 패스 없음), `weather.set`/`get` MCP(비: 입자 > 1000, 해 < 0.3, 바람 > 0, 안개 > 0.001, 이미지 변화, `frame_pending`. 맑음 복귀 뒤 같은 프레임 수 기준과 최대 채널 차 2 이하. 안개: 밀도 > 0.02, 티끌 > 1000. 폭풍 2 s 전환: 1 s 뒤 가중치 약 0.5, 젖음 지연, 낙엽 > 0, 밀도 0.5. 오디오 침대 한 번만 추가. 검증 오류 0).
  - `yr_pbr_tests "[weather]"`: 날씨 바람 → 진폭 배율(수동: 바람 비, JONSWAP: Hs 비, 1~3으로 자름, 약한 바람·NaN은 1).

## 남은 문제
- 잎·풀·반투명은 젖지 않는다. 굴뚝 연기 등 VFX 레시피는 날씨 바람을 받지 않는다. FFT 바다는 파장이 그대로다(IMPOSSIBLE.md).
- 강풍의 식생 흔들림은 비용 때문에 약 1.9배로 제한했다. 더 센 흔들림은 식생 컬링 여유를 줄이는 별도 작업(예: 바람 여유 대신 프레임별 실제 변위 상한)이 필요하다.
- MS1 3장면 날씨 측정은 생략했다(PM 승인, 에셋 재생성 비용).
