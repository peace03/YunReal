# Phase H-d: 트림 시트와 모듈러 레벨 자동 UV 띠 매핑

텍스처 한 장(트림 시트)에 가로 띠를 그려 두고, 모듈러 레벨의 모든 면을 역할과 실제 길이에 맞는 띠에 자동으로 붙입니다. 방 10개짜리 레벨의 방·복도·문틀·기둥·걸레받이·천장이 재질 하나로 그려집니다. 기본값은 꺼짐이고, 끄면 결과가 이전과 같습니다.

## 쓰는 법

MCP(`yunreal_player --mcp --scene <장면>`):

```json
{"name":"level.generate_modular","arguments":{
  "seed":42,"room_count":10,
  "trim_sheet":"samples/trim_sheets/industrial/trim_sheet.json",
  "trim_decals":0.8,"surface_detail":1.0,
  "save_path":"build/hd/my_level.yun.scene.json"}}
```

| 인자 | 뜻 | 기본 |
|---|---|---|
| `trim_sheet` | 시트 규격 파일. 비우면 기존 재질 5개 방식 | 없음 |
| `trim_decals` | 데칼 밀도 0~1 (물자국, 때, 균열, 환기구) | 0 |
| `surface_detail` | Phase A 매크로 변주·불완전성 층 0~1 | 0 |
| `trim_mesh_path` | 병합 메시 `.glb` 경로 | `<장면 폴더>/generated/` |

뒤의 세 인자는 `trim_sheet` 없이 쓰면 오류를 냅니다. 생성된 `.glb`와 저장한 장면은 새로 만든 파일이라 지워도 됩니다.

가져온 모델에도 같은 매핑을 쓸 수 있습니다(`asset.condition`):

```json
{"name":"asset.condition","arguments":{
  "source_path":"wall.glb","dest_dir":"assets/wall","license":{"spdx":"CC0-1.0"},
  "trim_sheet":"samples/trim_sheets/industrial/trim_sheet.json",
  "trim_role":"auto","trim_part_roles":{"frame":"door_frame"}}}
```

캡처와 측정 다시 하기(release 빌드 필요):

```powershell
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_h_d/tools/hd.py build    # 변형 장면 만들기 (build/hd)
python -P docs/experiments/phase_h_d/tools/hd.py shots
python -P docs/experiments/phase_h_d/tools/hd.py repeat   # 반복도
python -P docs/experiments/phase_h_d/tools/hd.py bench    # GPU가 한가할 때
```

## 시트 규격 (`schemas/yun.trim_sheet.schema.json`)

시트 하나는 알베도·노멀·거칠기·금속·AO 맵, 텍셀 밀도(`texels_per_meter`), 라이선스, 띠 목록을 가집니다. 띠는 `v_min`~`v_max`(위가 0), `role`, 선택값 `pitch_m`(무늬 주기)입니다. 로더는 범위를 벗어난 V, 겹친 띠, 모르는 역할, 빠진 라이선스를 거부합니다.

역할: `wall_panel`, `bevel_edge`, `baseboard`, `door_frame`, `pipe`, `vent`, `bolt_strip`. 바닥도 같은 재질을 쓰도록 선택 역할 `floor_panel`을 더했습니다(없으면 `wall_panel`).

### 샘플 시트 `industrial`

- 2048×2048, 512 px/m(시트 한 장 = 4 m × 4 m), 띠 8개, 띠 사이 여백은 양쪽 8 px.
- **라이선스 CC0-1.0, 출처: 직접 제작.** `samples/trim_sheets/industrial/make_industrial.py`가 numpy로 그립니다. 입력 이미지나 외부 에셋이 없습니다.
- JPG 3장(알베도, 노멀, ORM), 합계 약 2.5 MB.

## 매핑 방식

- U = 실제 길이 × 밀도 ÷ 시트 폭, V = 띠 안의 실제 높이. **면을 늘리지 않습니다.** 띠보다 높은 면은 줄로 자릅니다.
- UV를 월드 좌표에 고정해 맞닿은 벽의 무늬가 이어지고, 줄마다 주기 단위로 밀어 같은 패널이 세로로 겹치지 않게 합니다.
- 눈에 보이는 상자 129개를 병합 메시 하나(5,762 삼각형)로 바꿉니다. 걸레받이, 천장 볼트 띠, 배관, 환기 덕트, 문틀, 기둥 모서리는 실제 형상입니다.
- 충돌체, 조명, 카메라, NavMesh는 그대로입니다. 모든 변형에서 배치 해시(`13832563076610609186`), 물리 바디 109, NavMesh 폴리곤 148, 바닥 충돌 확인 10이 같습니다.

코드: `engine/asset`의 `trim_sheet.hpp`(규격·매핑), `engine/level_gen`의 `trim_level*.cpp`(레벨 메시·장면), `engine/runtime/src/runtime_level_gen.cpp`(MCP). 의존성 추가 없음.

## 밀도와 띠 확인

| | 측정값 |
|---|---|
| 목표 밀도 | 512 px/m |
| 만든 메시에서 잰 최소 / 최대 | 511.99 / 512.01 px/m |
| 띠 밖으로 나간 삼각형 | 0 |

`shots/hd_density.jpg`는 64 px 체커를 입힌 비교입니다. 기존 레벨은 상자마다 UV 0~1을 늘려 쓰므로 벽 조각마다 칸 크기가 다르고, 트림 쪽은 어디서나 같습니다. 색은 띠의 역할입니다.

## 성능 비교

RTX 3070 Laptop, 1080p, MainCamera, 변형마다 새 프로세스 3회(번갈아 실행)의 중앙값, 600프레임 예열 뒤 300프레임. 원자료 `results/hd_bench.json`.

| 변형 | 장면 드로우 | 재질 바인딩 | 전체 드로우 | 재질 텍스처 MB | VRAM MB | p50 ms | p99 ms | G-Buffer ms |
|---|---|---|---|---|---|---|---|---|
| 기존 레벨, 2K 재질 5벌 | 6 | 6 | 46 | 320 | 733 | 3.94 | 5.66 | 1.54 |
| 트림 시트 (JPG) | 2 | 2 | 26 | 64 | 477 | 3.01 | 4.27 | 0.71 |
| 트림 시트 (BC7/BC5) | 2 | 2 | 26 | 16 | 429 | 2.95 | 4.34 | 0.66 |
| 트림 + 데칼 + 불완전성 | 2 | 2 | 176 | 64 | 477 | 3.71 | 5.29 | 1.14 |
| 참고: 기존 레벨, 무늬 없는 단색 재질 | 6 | 6 | 46 | 0 | 412 | 2.74 | 4.21 | 0.45 |

장면 드로우와 재질 바인딩은 G-Buffer 기준, 전체 드로우는 그림자 4단계와 후처리·데칼까지 더한 값입니다.

- 같은 텍스처 품질(재질 5벌)과 비교하면 재질 텍스처 −80%(320 → 64 MB), VRAM −256 MB, p50 −23%(3.94 → 3.01 ms), 재질 바인딩 6 → 2입니다. 2개 중 하나는 목표 지점 발광 표시등입니다.
- 드로우 감소는 작습니다. 기존 레벨도 이미 (메시, 재질)별로 인스턴싱해 상자 130개를 6번에 그립니다.
- `multi`는 비교용으로 만든 것입니다. 저장소의 기존 모듈러 레벨은 텍스처 없는 단색 재질(`flat`)이라 트림보다 가볍습니다. `multi`는 시트의 띠를 2K 재질 5벌로 풀어 기존 방식(상자마다 UV 0~1)으로 입힌 장면입니다.
- 트림 쪽이 걸레받이·배관 등 형상은 더 많은데도 빠릅니다.
- 데칼과 불완전성을 켜면 p50 +0.70 ms입니다. 대부분 G-Buffer의 `surface_detail`(+0.43 ms)이고 데칼 150개는 0.22 ms입니다. 데칼은 하나당 드로우 하나라 전체 드로우는 176으로 늘어납니다.
- 측정 중 같은 기계에서 다른 작업의 디버그 시험이 돌고 있었습니다. 회차별 p50 차이는 0.07 ms 이내였습니다.

## 반복 줄이기

시트 하나만 쓰면 4 m마다 같은 무늬가 나옵니다. 기존 기능 두 가지만 써서 줄였습니다. 새 셰이더는 없습니다.

- 지연 데칼 150개: 물자국, 때, 균열, 그리고 시트의 환기구 띠를 잘라 쓴 벽 그릴
- `PostProcessVolume.surface_detail`(항목 176, 매크로 변주·불완전성)

벽 하나를 4 m 옆의 자신과 비교한 상관입니다. 조명 영향을 빼려고 알베도 버퍼로 쟀습니다(1이면 복사본).

| | 원본 해상도 | 16 px 평균(멀리서 볼 때) | 평균 차이(0~255) |
|---|---|---|---|
| 트림만 | 0.997 | 1.000 | 0.47 |
| 트림 + 데칼 + 불완전성 | 0.695 | 0.674 | 14.41 |

첫 배치(밀도 0.5, 1~2 m 데칼)는 화면에서 거의 보이지 않았습니다. 셰이더가 데칼 가장자리를 둥글게 지우기 때문이라 데칼을 1.6~4 m로 키우고 밀도를 0.8로 올렸습니다.

## 캡처

저장소 `shots/`(JPG), 1080p 원본 PNG는 `%LOCALAPPDATA%\YunReal\phase_hd_shots\hd_*`.

| 파일 | 내용 |
|---|---|
| `hd_compare.jpg` | 기존 재질 5개 / 트림 재질 1개 / 트림 + 데칼 + 불완전성 |
| `hd_repeat.jpg` | 같은 벽의 반복 줄이기 전후 |
| `hd_density.jpg` | 64 px 체커로 본 텍셀 밀도와 띠 |
| `hd_closeup.jpg` | 문틀·문턱, 기둥·걸레받이·환기구, 배관·천장 몰딩 근접 |

## 검증

| 항목 | 결과 |
|---|---|
| release·debug 빌드 (`/W4 /WX`) | 통과, 경고 0 |
| debug 전체 시험 (리베이스 트리, 1172건) | 1168 통과, 3 건너뜀(Steam Audio, 기존), 1 실패 → 수정 후 통과 |
| 지형 G-Buffer 1080p 시간 시험(제외 허용 항목) | 통과 |
| Vulkan 검증 오류 | 0 (레이어 활성 확인, 변형 6종 캡처) |
| 라이선스 검사 / packs 검사 / 스킬 린트 | OK / 0건 / 0건 |
| 새 의존성 | 없음 |

실패 1건은 이번에 넣은 시험이었습니다. Windows 체크아웃이 `trim_sheet.json`을 CRLF로 바꾸면 문자열 비교가 깨졌고, 텍스트 모드로 읽게 고친 뒤 에셋 시험 106건을 다시 돌려 모두 통과했습니다. 그 뒤 바뀐 코드는 그 시험 파일 한 줄뿐이라 전체 시험은 다시 돌리지 않았습니다.

**기본 꺼짐 0 픽셀**: `origin/main`(`8353e1a`) 플레이어와 1080p 캡처를 비교했습니다. 최대 차이와 달라진 픽셀 모두 0입니다(리베이스 전 빌드로 측정).

| 장면 | 최대 차이 | 다른 픽셀 |
|---|---|---|
| 경로 D `player` / `review_cam` | 0 / 0 | 0 / 0 |
| `pbr_spheres` | 0 | 0 |
| `level.generate_modular`(트림 없음) | 0 | 0, 저장된 장면 파일도 바이트까지 같음 |

**perf_gate** (`pathd_ms1`, 3회, 1080p, 리베이스 트리, 경로 D는 공식 에셋)

| 장면 | p50 ms | p99 ms | 판정 |
|---|---|---|---|
| pathd_d12_player | 13.25 | 15.85 | PASS |
| pathd_d12_review_cam | 13.24 | 14.28 | PASS |
| ms1_coast_player | 4.38 | 6.08 | PASS |
| ms1_canyon_player | 1.94 | 3.35 | PASS |
| ms1_meadow_player | 2.55 | 3.73 | PASS |

MS1 세 장면은 stage3 에셋이 없는 가벼운 장면이라 참고값입니다. 다른 회차의 MS1 실패는 IMPOSSIBLE.md에 적었습니다.
