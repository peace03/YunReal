# 그림체 프리셋과 직교(쿼터뷰) 카메라

3D 장면의 그림체를 한 번의 호출로 바꾸고, 같은 장면을 쿼터뷰로 보여 줍니다. 기본값 `photoreal`은 지금까지와 0픽셀 차이이고 패스도 파이프라인도 만들지 않습니다. 새 의존성·외부 코드·외부 에셋은 없습니다.

## 써 보기

MCP(`yunreal_player --mcp`):

```json
{"name":"render.set_style_preset","arguments":{"preset":"cel_shading"}}
{"name":"render.set_style_preset","arguments":{"preset":"pixel_art","pixel_height":216,"outline":0.6}}
{"name":"render.get_style_preset","arguments":{}}
{"name":"camera.set_projection","arguments":{"mode":"isometric","target":"Hero","ortho_height_m":12}}
```

Luau:

```lua
yr.render.set_style_preset("watercolor", { strength = 0.8 })
yr.render.set_projection("isometric", { target = "Hero", ortho_height_m = 12 })
```

장면 파일에는 `RenderStyle` 컴포넌트와 `Camera.projection`(`perspective`·`orthographic`·`isometric`)으로 저장됩니다. 값과 범위는 `schemas/yun.scene.schema.json`에 있습니다. `yunreal-game-brief` 스킬의 1라운드에 그림체·시점 질문(7번)을 넣었습니다.

## 프리셋

| 프리셋 | 어울리는 곳 | 추가 GPU ms, 1080p (fx / 풀밭 / 경로 D) | 솔직한 평가 |
|---|---|---|---|
| `photoreal` | 실사(기본) | 0 | 변화 없음 |
| `cel_shading` | 만화풍 액션 | 0.30 / 0.29 / 0.30 | 캐릭터·건물에서 좋음. 짧은 풀에 검은 점 |
| `retro_3d` | 옛 콘솔, 저해상도 공포 | 0.05 / 0.05 / 0.05 | **가장 약함**: 큰 픽셀과 디더뿐 |
| `pixel_art` | 도트 RPG·전략 | 0.22 / 0.22 / 0.24 | 큰 도형·쿼터뷰에서 좋음. 식생에서 지저분 |
| `sketch` | 연필 그림, 이야기 | 0.48 / 0.48 / 0.63 | 좋음. 위에서 본 숲은 평평한 회색 |
| `watercolor` | 그림책, 탐험 | 0.77 / 0.78 / 0.80 | 숲에서 가장 좋음. 작은 인물은 윤곽이 뭉개짐 |
| `1bit` | 흑백 2색 퍼즐·미스터리 | 0.13 / 0.13 / 0.14 | 또렷함. 어두운 숲은 복잡 |
| `wireframe` | 형상 확인, 해커 화면 | 0.21 / 2.02 / **19.5** | 단순한 장면에서 좋음. 식생에서는 선이 화면을 메움 |

값은 `results/gpu_ms.json`입니다(RTX 3070 Laptop, 프리셋마다 켬/끔을 번갈아 3회 × 12프레임, 중앙값). `wireframe`만 전체 프레임 차이로 적었습니다. G버퍼를 선으로 한 번 더 그리는 비용이 기존 패스와 같은 이름으로 잡히기 때문입니다. 나머지는 새 패스 시간의 합입니다.

그림: `shots/presets_arena.jpg`, `shots/presets_forest.jpg`, `shots/presets_isometric.jpg`, `shots/weak_cases.jpg`. 원본 1080p 전체는 `%LOCALAPPDATA%\YunReal\style_shots\`에 있습니다.

## 구조

- `render::StylePass`(`style_pass.hpp`, `shaders/postfx/style*.slang`)가 톤매핑 뒤, 화면 효과와 HUD 앞에서 `final_ldr`을 다시 그립니다. 깊이·노멀·알베도를 읽어 외곽선과 표면에 붙는 빗금을 만듭니다.
- `wireframe`은 `render::register_wireframe_lines`가 G버퍼를 선 채우기 파이프라인으로 한 번 더 그립니다. 분할 보기 작업에서 그대로 쓸 수 있습니다.
- 쿼터뷰는 카메라 Transform을 바꾸지 않고 대상 주위에서 위치를 계산합니다. 그림자 분할·안개·AO·DOF·모션 블러가 직교 깊이를 씁니다. 큰 픽셀 프리셋에서는 카메라를 픽셀 단위로 맞춥니다.

## 0픽셀을 지키려고 바꾼 설계

처음에는 깊이 셰이더 안에서 실행 시 분기로 직교를 처리했습니다. 원근 화면에서 분기를 타지 않는데도 장면마다 6~21픽셀이 1/255 정도 달라졌습니다. 파일을 하나씩 되돌려 보니 원인은 `common/depth.slang` 하나였고, `select`로 써도 같았습니다. 그래서 직교 코드를 전부 `#ifdef YR_ORTHOGRAPHIC`로 옮기고, 직교 카메라를 쓸 때만 RHI가 변형을 만들어 끼웁니다.

처음 쓴 비교 도구는 차이를 회색조로 바꿔 파랑 채널의 1/255 차이를 놓칠 수 있었습니다. 채널별 비교로 고친 뒤 다시 쟀습니다(`results/zero_px.json`, `results/zero_px_pathd.json`, 1080p, 빌드당 2회).

| 장면 | 이전 빌드 대 새 빌드 | 이전 빌드끼리 |
|---|---|---|
| fx · arena · skyline · spheres · 경로 D | 0 | 0 |
| 풀밭 | 0~5 | 5 |

풀밭은 이전 빌드끼리도 실행마다 5픽셀이 달라, 두 빌드에서 똑같은 이미지가 나오는 것(최소 0)으로 판정했습니다.

## perf_gate

경로 D 공식 에셋을 복원해(잠금 파일 163개 SHA-256 일치) 쟀습니다. 예산은 p50 15.0 ms입니다.

| 장면 | 새 빌드 p50 / p99 (3회) | 판정 | 번갈아 잰 p50 중앙값: 이전 → 새 |
|---|---|---|---|
| pathd_d12_player | 13.41 / 24.08 ms | PASS | 13.25 → 13.36 |
| pathd_d12_review_cam | 13.35 / 20.89 ms | PASS | 13.54 → 13.83 |

- 검증 오류와 정상 상태 파이프라인 생성은 0입니다. 새 빌드의 개별 실행 p50은 최대 14.69 ms였고, 이전 빌드도 13.25~14.14 ms로 흔들렸습니다.
- 같은 3회 실행에서 MS1 세 장면은 `p99_over_p50` 1.94·1.94·2.12로 한도 1.8을 넘어 **FAIL**이었습니다. 에셋이 없는 장면이고 배경 GPU 부하가 최대 41 %였습니다. 이어서 이전·새 빌드를 번갈아 3회씩 쟀을 때는 양쪽 모두 한도를 넘지 않았습니다(`results/perf_gate_ab.txt`).

## 움직임

쿼터뷰에서 카메라를 4 mm씩 옮긴 연속 캡처에서 24/255 넘게 바뀐 픽셀의 비율입니다(`results/seq_change.json`).

| photoreal | cel | retro_3d | pixel_art | sketch | watercolor | 1bit | wireframe |
|---|---|---|---|---|---|---|---|
| 0.12 % | 0.75 % | 0.48 % | 1.69 % | 1.56 % | 0.16 % | 0.76 % | 1.46 % |

## 검증

- 전체 디버그 시험 1,206개(3조각 동시 실행, `sdk/ts`는 `npm ci` 뒤): **1,202개 통과, 4개 건너뜀(Steam Audio 3개, VFX 플립북 비교 1개), 실패 0개.** 실패하는 것으로 알려진 지형 G버퍼 시간 시험도 이번에는 통과했습니다.
- 새 시험: 0픽셀·파이프라인 수, 프리셋 7종, 큰 픽셀 격자, 직교 크기 유지, 변형을 한 번만 만드는지, 잘못된 입력, Luau, 장면 저장.
- 캡처와 프리셋·직교 시험에서 Vulkan 검증 오류 0. 디버그·릴리스 빌드에서 우리 코드의 경고 0(외부 fastgltf·quickjs 경고만 있음).
- `check_third_party_licenses.py`, `check_packs.py`(AI SBOM), `skills_sync.py --check` 통과.

## 사고 기록: 사용자 바탕화면에 창이 떴음

작업 중 `cmd //c "scripts\\build.ps1"`을 실행해 사용자 바탕화면에 메모장 창(build.ps1 내용)이 약 7분간(02:25~02:32) 떠 있었습니다. 창을 띄우지 말라는 규칙을 어긴 제 실수입니다. 부모 프로세스로 제가 연 것임을 확인하고 정상 종료했으며, 사용자의 메모장 탭 파일은 바뀌지 않았습니다. 이후 `.ps1`은 `powershell -File`로만 실행했습니다.

## 다시 재기

```powershell
python -P docs/experiments/style_presets/tools/style.py shots --only fx,arena
python -P docs/experiments/style_presets/tools/style.py zero --base <이전 player.exe> --base-root <이전 소스 트리>
python -P docs/experiments/style_presets/tools/style.py bench
python -P docs/experiments/style_presets/tools/style.py seq
```
