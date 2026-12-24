# Phase H-b: 바이옴 풀과 렌즈 물방울

두 기능 모두 기본값에서 이전 빌드와 0픽셀 차이입니다. 새 의존성·외부 코드·외부 에셋은 없습니다.

## 써 보기

```powershell
. .\scripts\vulkan_env.ps1
build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples\grass\biome_demo.yun.scene.json --edit-overlay
```

- 상단 바에서 **Biome Grass**: 프리셋 버튼 4개, 모양·색·역광 슬라이더. **Lens Droplets**: 스위치, 룩 슬라이더, Water splash / Dust 버튼. 두 패널은 닫힌 채로 시작하고 `F1`로 오버레이를 켜고 끕니다. 편집은 Ctrl+Z로 되돌립니다(드래그 한 번 = 한 단계).
- MCP:

```json
{"name":"grass.set","arguments":{"preset":"autumn_gold","params":{"width_m":0.02,"tip_color":[0.6,0.4,0.1]}}}
{"name":"weather.set","arguments":{"state":"rain","transition_s":0}}
{"name":"camera.lens","arguments":{"enabled":true}}
{"name":"camera.splash","arguments":{"kind":"dust","intensity":0.8,"uv":[0.3,0.6]}}
```

`camera.splash`·`camera.lens`는 시퀀스 이벤트 트랙에서도, C++에서는 `EngineRuntime::splash_camera("water", 1.0f)`로도 부를 수 있습니다.

## 1. One Blade, Any Biome

기존 GPU 베지어 풀(`GrassField`) 하나로 네 바이옴을 냅니다. 메시·텍스처·파이프라인은 늘지 않았고, 풀 UBO만 커졌습니다.

| 요청 | 필드 |
|---|---|
| 가닥 폭, 키 | `width_m`, `min_height_m`, `max_height_m` (기존) |
| 끝 가늘어짐 | `tip_taper` (새로) |
| 휨 | `bend` (기존), `rest_lean` (새로) |
| 뭉침 | `clump_tightness` (새로: 뿌리를 덩어리 중심으로 모음), `clump_size_m`·`clump_strength` (기존) |
| 뿌리색 + 지면 상속 | `root_color`, `root_ground_inherit` (새로), `ground_blend` (기존) |
| 중간색·끝색 | `base_color`, `tip_color` (기존) |
| 큰 색 얼룩 | `macro_color`, `macro_strength`, `macro_scale_m` (새로) |
| 역광 투과 | `backlight`, `backlight_color` (새로), `translucency` (기존) |

- 프리셋: `samples/grass/biomes/{meadow,autumn_gold,dry_steppe,swamp_reed}.yun.grass.json`, 스키마 `schemas/yun.grass.schema.json`. 룩 필드만 담아 `max_blades`·`layer_density`·`seed`는 건드리지 않습니다.
- 모르는 키와 범위 밖 값은 오류이고 라이브 값을 바꾸지 않습니다.
- 비교 그림: `shots/hb_biomes_sunlit.jpg`, `shots/hb_biomes_backlit.jpg`.

## 2. 렌즈 물방울

- **모델** (`engine/ecs/src/lens_droplets.cpp`, 시뮬레이션 스텝마다): 젖음 목표 = 날씨 비 가중치 × 카메라 피치 노출 × (1 − 실내 차폐) × `lens_droplets_amount`. 젖는 데 약 1.5초, 마르는 데 `lens_droplets_evaporation_s`(5 % 남음). 먼지는 4배 오래 남고 물에 씻깁니다.
- **camera elevation 해석**: 카메라의 상하각(피치)으로 보았습니다. 아래를 보면 노출 0.1, 수평 약 0.6, 위를 보면 1입니다. 해발 고도는 쓰지 않습니다.
- **실내 차폐**: 카메라에서 위로 물리 광선 5개(수직 1, 35° 기울임 4, 40 m, 약 10 Hz)를 쏘아 막힌 비율.
- **그리기**: 반해상도 컴퓨트 1회로 물방울 맵(굴절 오프셋, 물 마스크, 하이라이트/먼지)을 만들고, 톤맵 변형(`YR_LENS_DROPLETS`)이 배경을 굴절·5탭 흐림·하이라이트합니다. 전체 해상도 복사 패스가 없습니다. 정지 방울, 중력 방향으로 멈칫거리며 흐르는 방울과 자국, 물보라, 먼지가 모두 절차 생성입니다.
- 꺼져 있으면 파이프라인도 텍스처도 만들지 않고 기존 톤맵을 씁니다.
- 널리 쓰이는 Shadertoy "Heartfelt"는 CC BY-NC-SA라 쓰지 않았고, 패턴은 새로 만들었습니다.
- 비교 그림: `shots/hb_lens_demo.jpg`, `shots/hb_lens_pathd.jpg`.

## 측정 (RTX 3070 Laptop, 1920×1080, 릴리스)

원자료: `results/bench.txt`(6라운드 × 30프레임, 번갈아 재고 중앙값), `results/perf_gate.txt`.

**풀** (데모 장면, `grass_generate` + `grass_gbuffer`)

| 설정 | 합계 | 차이 |
|---|---|---|
| 이전 룩 | 1.048 ms | |
| 같은 가닥 수, 새 색 기능 전부 | 1.054 ms | +0.006 ms |
| 같은 가닥 수, 새 기능 전부(모양 포함) | 1.090 ms | +0.042 ms |

| 프리셋 | 가닥 | 합계 |
|---|---|---|
| meadow | 235,748 | 1.202 ms |
| autumn_gold | 227,718 | 1.274 ms |
| dry_steppe | 240,517 | 1.022 ms |
| swamp_reed | 83,622 | 1.061 ms |

**렌즈** (물방울 맵 + 톤맵)

| 설정 | 맵 | 톤맵 | 합계 | 차이 |
|---|---|---|---|---|
| 꺼짐 | 0 | 0.154 | 0.154 ms | |
| 비 | 0.091 | 0.218 | 0.310 ms | +0.156 ms |
| 비 + 물보라 + 먼지 | 0.102 | 0.232 | 0.334 ms | +0.180 ms |

목표(0.1~0.2 ms 이하) 안이지만 0.1 ms에는 못 미칩니다.

**0픽셀**: origin/main(`db18be1`) 플레이어와 1280×720에서 비교. 데모 `cam`, 경로 D `review_cam`, 경로 D `player` 세 화면 모두 PNG 해시가 같습니다.

**perf_gate** (`pathd_ms1`, 3회, 경로 D 에셋 복원): PASS. `pathd_d12_player` p50 13.31 / p99 15.91 ms, `pathd_d12_review_cam` p50 13.27 / p99 14.19 ms. 정상 상태 파이프라인 생성 0, 검증 오류 0. 두 기능은 이 장면에서 꺼져 있습니다.

## 시험

- 전체 디버그 시험 1,147개(검증 레이어 켬, 병렬 4): 첫 실행에서 40개 실패. 새 worktree에 `sdk/ts/node_modules`가 없던 탓이라 `npm ci` 뒤 실패분만 직렬로 다시 돌려 39개가 통과했습니다.
- 남은 1개(`D1: generated SDK d.ts matches ...`)는 이 작업의 실제 누락이었습니다. `sdk/ts/yunreal.d.ts`에 렌즈 필드를 넣어 고쳤고 통과합니다. 고친 뒤에는 d.ts 관련 시험만 다시 돌렸습니다(바뀐 파일은 이 선언 파일과 문서뿐).
- 최종 실패 0. Steam Audio 시험 3개는 SDK가 없어 건너뜁니다.
- 알려진 지형 G-Buffer 시간 시험(`Terrain G-Buffer pass fits the 1080p budget`)은 이번에는 통과했습니다.
- 새 시험: `test_grass_biome_lens.cpp`, `test_postfx_lens.cpp`, `test_runtime_look_polish.cpp`, `test_pbr_grass.cpp`(추가분), `test_editor_overlay.cpp`의 `[h_b]`.
- 디버그·릴리스 빌드 경고 0, 라이선스 검사 통과(새 의존성 없음), `skills_lint` 지적 0.

## 도구

- `tools/hb.py biomes|lens|bench|zero`: 캡처, 비용 측정, 기준 빌드와의 픽셀 비교.
- `tools/make_demo_terrain.py`: 데모 장면의 하이트맵과 흙 텍스처(직접 생성).
- 오버레이 캡처: `yr_editor_overlay_tests.exe "[.hb_capture]"`.
- 원본 캡처: `%LOCALAPPDATA%\YunReal\phase_h_shots\hb_*.png`.
