# Phase I-4: 범용 셰이더 효과 3종

디졸브/리빌, 굴절/왜곡, 2D 유체 텍스처입니다. 특정 장르에 묶이지 않고, AI가 브리프를 보고 `fx.presets`에서 고릅니다. 모두 기본 꺼짐이고, 꺼진 상태는 이전 빌드와 0픽셀 차이입니다. 새 의존성·외부 코드·외부 에셋은 없습니다.

## 써 보기

```powershell
. .\scripts\vulkan_env.ps1
build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene samples\fx\fx_showcase.yun.scene.json --play samples\fx\fx_play.luau
```

`1` 디졸브·재조립, `2` 스텔스, `3` 실드·포털, `4` 물속, `5` 스캔 리빌, `6` HUD 디졸브, `F` 충격파, `E` 1.2초 홀드 = 충전 → 충격파 → 모드 전환.

MCP(`yunreal_player --mcp`):

```json
{"name":"fx.presets","arguments":{}}
{"name":"surface_fx.set","arguments":{"entity":"Vase","preset":"burn_away","animate_to":1,"duration_s":1.5}}
{"name":"screen_fx.shockwave","arguments":{"entity":"Crate","radius":4,"strength":0.9}}
{"name":"screen_fx.set","arguments":{"preset":"lobby_fluid","backdrop":{"viscosity":0.6,"speed":0.3}}}
```

도구 8개: `fx.presets`, `surface_fx.set/get`, `screen_fx.set/get/shockwave/transition/hold`. 준 키만 바뀌고, 모르는 키와 범위 밖 값은 오류이며 라이브 값을 바꾸지 않습니다. 모든 매개변수와 범위는 `schemas/yun.scene.schema.json`의 `SurfaceFx`·`ScreenFx`에 있습니다. 시퀀스 이벤트 트랙과 Luau `yr.call`에서도 쓸 수 있습니다.

## 1. 디졸브 / 리빌

- **물체** (`SurfaceFx.dissolve`): 마스크 `noise`·`fluid`·`sweep`·`radial`·`cutaway`, 진행도 0~1, 테두리 색·폭·강도, 그림자도 함께 잘림. `stealth`를 올리면 사라진 부분이 배경을 굴절시키는 망토로 남습니다. `cutaway`는 카메라와 대상 사이의 벽에 구멍을 냅니다.
- **가려진 실루엣** (`SurfaceFx.see_through`): 다른 물체에 가린 부분만 색으로 보입니다.
- **화면 레이어** (`ScreenFx.reveal`): 3D 화면 또는 UI 레이어. 덮개는 단색·얼린 화면·유체·스캔(깊이·노멀 윤곽선)입니다. UI 레이어의 빛 테두리는 UI 픽셀이 있는 곳에만 그려집니다.
- 그림: `shots/i4_dissolve_reveal.jpg`, `shots/i4_ui.jpg`

## 2. 굴절 / 왜곡

- **충격파 링**: 화면 좌표나 월드 좌표·엔티티 중심, 동시 8개, 색 분산과 밝기.
- **연속 왜곡**: `heat`(아지랑이), `underwater`(물속, 색조), `glass`(고정 무늬 유리). 사각형 영역과 가장자리 흐림, UI 포함 여부(`layer = all`).
- **전환 훅**: `ScreenFx.transition.enabled`이면 기존 `begin_scene_transition`을 따라갑니다. 옛 장면의 마지막 화면을 얼려 두고, 새 장면이 준비되면 소용돌이 렌즈와 함께 드러냅니다. 게임 모드 전환은 `screen_fx.transition`을 부른 뒤 장면을 바꾸면 됩니다.
- **홀드 훅**: `transition.hold_action`에 기존 입력 시스템의 Hold 트리거 이름을 적으면, 누르는 동안 화면이 중심으로 당겨지고 완료 시 충격파가 한 번 납니다. 진행도는 `InputActionSystem::hold_progress`와 Luau `yr.hold`로도 읽습니다.
- 그림: `shots/i4_refraction.jpg`

## 3. 2D 유체 텍스처

- VFX 플립북이 쓰던 CPU Stable Fluids 해석기를 `fluid_sim.hpp`로 떼어 함께 씁니다. 분리 뒤에도 플립북 바이트가 같습니다(fire·smoke, 32·64 px, 시드 7의 FNV 해시 일치, 32 px는 릴리스 시험에 고정).
- 작업자 스레드에서 한 번 구워 64프레임 반복 텍스처(색 혼합, 밀도, 움직임 벡터)로 올립니다. 재생 중 GPU 비용은 샘플링뿐입니다. 프레임 사이는 움직임 벡터로 보간합니다.
- `source` 3종: `ink`(타일링), `smoke`·`fire`(연기 기둥 한 개). 매개변수: `viscosity`(점성 확산), `speed`, 색 2개, 불투명도, 타일, 좌표계(`uv`·`object`·`world` 삼면), 프레넬.
- 쓰는 곳: 불투명·투명 재질 모두, 디졸브 마스크, 화면 리빌 마스크, UI 아래 배경(`ScreenFx.backdrop`).
- 굽는 시간(릴리스, 128²): ink 1.2~1.7초, smoke 0.76~0.98초, fire 0.78~1.03초. 256² ink 약 7초.
- 그림: `shots/i4_fluid.jpg`(점도 0과 1 비교 포함)

## 측정 (RTX 3070 Laptop, 1920×1080, 릴리스)

**GPU 비용** (`results/bench.json`, 데모 장면, 3라운드 × 12프레임, 켬·끔을 번갈아 재고 패스별 중앙값의 차이)

| 효과 | 추가 GPU ms | 패스 |
|---|---|---|
| 디졸브 물체 3개 | +0.034 / +0.020 | `pbr_gbuffer` / `csm_cascade_0` |
| 스텔스 망토(캐릭터 1) | +0.029 | `pbr_transparent_forward` |
| 화면 리빌(스캔) | +0.124 | `screen_fx` |
| 화면 리빌(잉크 유체 마스크) | +0.110 | `screen_fx` |
| 충격파 링 1개 | +0.044 | `screen_fx` |
| 아지랑이 | +0.231 | `screen_fx` |
| 물속 | +0.063 | `screen_fx` |
| 장면 전환(진행 0.5) | +0.128 | `screen_fx` |
| UI 뒤 유체 배경 | +0.071 | `screen_fx` |
| 유체 방패 + 포털 | +0.138 / +0.014 | `pbr_transparent_forward` / `pbr_gbuffer` |

전체 프레임 시간의 차이는 배경 부하의 흔들림(±0.3 ms 이상)이 효과보다 커서 쓰지 않았습니다.

**꺼짐 = 0픽셀** (`results/zero.json`, `origin/main` `6bf1a5b` 빌드 대 새 빌드, 1080p `lit`, 24프레임)

| 장면 | 다른 픽셀 |
|---|---|
| fx_showcase · arena · pbr_gallery · skyline_pose | 0 · 0 · 0 · 0 (SHA-256 일치) |
| grass_demo (각 5회) | 0 (이 장면은 이전 빌드끼리도 실행마다 몇 픽셀이 달라, 같은 이미지가 두 빌드에서 나오는지로 판정) |

시험에서도 확인합니다: 효과 컴포넌트가 있지만 꺼진 장면은 이미지와 만들어진 파이프라인 수가 컴포넌트 없는 장면과 같습니다.

**perf_gate** (`results/perf_gate.txt`)

경로 D 공식 에셋(잠금 파일 163개 SHA-256 일치)을 복원하고 GPU가 쉬는 때(측정 전 연속 5회 사용률 5 % 미만, 측정 중 다른 프로세스 0~4 %) 3회 쟀습니다. 효과는 모두 꺼진 상태입니다.

| 장면 | p50 | p99 | 최대 | 판정 |
|---|---|---|---|---|
| pathd_d12_player | 11.07 ms | 12.62 ms | 13.47 ms | PASS |
| pathd_d12_review_cam | 10.90 ms | 13.39 ms | 15.30 ms | PASS |

예산은 p50 15.0 ms이고, 검증 오류와 정상 상태 파이프라인 생성은 모두 0입니다.

## 검증

- 전체 디버그 시험 1,192개(3조각 동시 실행): 1,187개 통과, 4개 건너뜀, 1개 실패.
  - 실패: #948 `ECR-G09 streaming 15`. 1 ms 간격 400번 안에 비동기 로드가 끝나야 하는 시험이라 부하에 약합니다. 단독으로 다시 돌리면 통과합니다(디버그 2/2, 릴리스 1/1).
  - 건너뜀: Steam Audio를 빌드하지 않아 3개, 최적화 빌드에만 기준 해시가 있는 플립북 시험 1개(릴리스에서 통과).
  - 알려진 지형 G-Buffer 시간 시험(#1087 `Terrain G-Buffer pass fits the 1080p budget`)은 이번 실행에서 통과했습니다.

- `/W4 /WX` 릴리스·디버그 모두 프로젝트 코드 경고 0.
- Vulkan 검증 오류 0: 새 시험 전부, 캡처 도구, 창 모드 실행(`samples/fx/fx_play.pad.txt`). 창 모드 시작 때 나오는 "Vertex attribute not consumed" 경고 5건은 효과를 켜기 전의 HUD 파이프라인에서 나옵니다.
- 라이선스 검사 `check_third_party_licenses.py` OK(의존성 추가 없음), AI SBOM `check_packs.py` 9팩, 지적 0.

## 찾아서 고친 것

- **Slang 컴파일러 접근 위반**: 진입점 함수를 다른 진입점에서 부르면 컴파일 중에 프로세스가 죽습니다. `transparent_forward.slang`에 전처리 분기를 두어 함수로 부르게 했고, 기본 경로의 토큰은 그대로입니다.
- 진행도 1에서 마스크 값이 정확히 1인 픽셀이 남던 문제, 상자 안에서 시작하는 `radial` 마스크의 앞 절반이 헛돌던 문제, UI 리빌이 UI 쪽 알파를 남기던 문제.
- AgX 톤매핑에서 테두리가 하얗게 떠서 프리셋과 기본값의 채도를 올리고 강도를 낮췄습니다.

## 재현

```powershell
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_i4/tools/i4.py shots
python -P docs/experiments/phase_i4/tools/i4.py ui
python -P docs/experiments/phase_i4/tools/i4.py zero --base <이전 빌드>\yunreal_player.exe [--only grass_demo --repeat 5]
python -P docs/experiments/phase_i4/tools/i4.py bench --json bench.json
```

원본 캡처: `%LOCALAPPDATA%\YunReal\phase_i_shots\i4_*.png`
