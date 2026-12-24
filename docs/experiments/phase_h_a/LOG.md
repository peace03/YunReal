# Phase H-a: Poly Haven CC0 포토스캔 검색·가져오기

## 쓰는 법

MCP(`yunreal_player --mcp --scene <장면>` 또는 에디터):

```json
{"name":"asset.search_polyhaven","arguments":{"type":"models","query":"mossy rock","limit":5}}
{"name":"asset.fetch_polyhaven","arguments":{"id":"boulder_01","resolution":"2k","position":[0,0,0],"yaw_deg":60}}
{"name":"asset.fetch_polyhaven","arguments":{"id":"forrest_ground_01","size_m":120,"entity_id":"ground"}}
{"name":"asset.fetch_polyhaven","arguments":{"id":"rogland_overcast"}}
```

명령줄(장면 배치는 하지 않음):

```powershell
yunreal_cli polyhaven search --type textures --query "mossy rock" [--category rock] [--limit 10]
yunreal_cli polyhaven fetch rogland_overcast --res 2k [--format exr]
yunreal_cli polyhaven --clean-cache
```

예제 장면 다시 만들기(네트워크와 release 빌드 필요):

```powershell
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_h_a/tools/ha_assemble.py
build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene docs/experiments/phase_h_a/scene/ha_after.yun.scene.json
```

`ha_after.yun.scene.json`은 `scene/polyhaven/`(git 제외)의 파일을 참조하므로 위 스크립트를 먼저 돌려야 보입니다.

## Poly Haven API 약관 (2026-12-24 확인)

출처: <https://github.com/Poly-Haven/Public-API/blob/master/ToS.md>, `README.md`, <https://polyhaven.com/our-api>.

- **상업적 이용 조건 없음.** 2.1 "including commercial use, at no charge. There is no non-commercial restriction and no commercial license requirement", 2.3 "Using the API to generate revenue, directly or indirectly, is explicitly permitted". our-api 페이지의 공지(2026-07-18 표기)는 상업 이용까지 무료로 바뀌었다고 알립니다.
- 2.4: 모든 호출에 소프트웨어 이름과 맞는 고유한 `User-Agent` 또는 `Referer`가 있어야 합니다. 엔진은 `YunReal-AssetTool/0.1`을 보냅니다(이름·이메일 없음).
- 2.5: **실시간 API를 쓰는** 소프트웨어는 사용자에게 Poly Haven 출처를 보여야 합니다. 받은 CC0 에셋에는 표기 의무가 없습니다. 표시 위치: MCP 응답의 `attribution`, CLI 도움말·검색 결과, 에디터 "AI Bridge / MCP Live Console" 패널.
- 4.1~4.2: 예고 없이 바뀌거나 중단될 수 있고 가용성 보장이 없습니다. API 코드는 AGPL이지만 엔진은 그 코드를 쓰지 않고 HTTP로 호출만 합니다.

## 확인한 API 경로

| 경로 | 용도 |
|---|---|
| `/assets?type=hdris\|textures\|models[&categories=]` | 목록·메타데이터 |
| `/search?q=&type=&limit=` | 키워드(의미) 검색. 결과는 점수순이 아니어서 엔진이 정렬 |
| `/info/{id}` | 종류(0 HDRI, 1 텍스처, 2 모델), 이름, 저작자, 치수(mm) |
| `/files/{id}` | 해상도·형식별 `url`, `size`, `md5`, glTF의 `include` |

## 구성

- `engine/asset`: `polyhaven.hpp/.cpp`(검색·검증 다운로드·캐시), `polyhaven_http.cpp`(WinHTTP), `polyhaven_exr.cpp`, `asset_conditioner_images.cpp`
- `engine/ai_bridge/src/mcp_polyhaven_tools.cpp`: 두 MCP 도구
- `apps/yunreal_cli/src/cmd_polyhaven.cpp`
- 캐시: `%LOCALAPPDATA%\YunReal\polyhaven-cache`(`YR_POLYHAVEN_CACHE`로 변경). 저장소 밖이라 커밋되지 않습니다. 장면 폴더에 복사된 `polyhaven/`은 사용자 프로젝트 파일이며, 이 실험 폴더에서는 `.gitignore`로 뺐습니다.

에셋 종류별 처리:

| 종류 | 받는 것 | Asset Conditioner | 배치 |
|---|---|---|---|
| 모델 | glTF + bin + 텍스처 | `condition_asset`(단위, 충돌체, PBR 범위, provenance). 피벗은 `origin`: 스캔은 y=0이 지면 | 엔티티(위치·요) |
| 텍스처 | albedo, normal(GL), roughness, AO, displacement, arm | `condition_images`(라이선스, 해상도·알베도 범위, provenance) | `size_m` 지면 + 새 재질(POM) |
| HDRI | `.hdr` 또는 `.exr`(→`.hdr`) | `condition_images`(2:1, 최대 휘도, provenance) | `settings.environment_hdri` |

다운로드 방어: `https`이고 호스트가 `api.polyhaven.com`·`dl.polyhaven.org`일 때만, 리다이렉트 거부, 파일 256 MB·에셋 512 MB·API 응답 16 MB 상한, API의 크기와 MD5 일치, 상대 경로는 `[A-Za-z0-9_.-]`만(`..` 불가), 캐시 안 링크 거부, 표지 파일 없는 폴더는 지우지 않음.

## 함께 고친 결함

실행 중 `scene.patch`의 `/settings/...` 연산이 성공으로 응답하고 버려졌습니다(설정 없이 만든 문서에 패치). `SceneManager::patch_scene_atomic`이 활성 설정을 받아 돌려주게 고쳤습니다(`[scene][patch]` 시험 추가). 이것이 없으면 HDRI 배치가 적용되지 않습니다.

## 의존성

- 추가: `syoyo/tinyexr` v1.0.13(BSD-3-Clause)와 동봉 miniz(MIT). 요청·최신은 v3.5.0이지만 이 MSVC(14.51)에서 `safec.h` 구문 오류와 `cl.exe` 내부 컴파일러 오류로 빌드되지 않았습니다.
- HTTP(WinHTTP)와 MD5(BCrypt)는 Windows 기본 라이브러리입니다.

## 캡처

`shots/`(저장소, 720p JPG), 원본 1080p PNG는 `%LOCALAPPDATA%\YunReal\phase_h_shots\ha_*`.

| 파일 | 내용 |
|---|---|
| `ha_before.jpg` | 기본 도형 자리표시자 |
| `ha_after.jpg` | 흐린 HDRI + 지면 스캔 텍스처 + 바위 세트·바위·그루터기 |
| `ha_sunny_hdri_speckle.jpg` | 같은 장면, 해가 있는 HDRI: 젖은 듯한 반짝임(IMPOSSIBLE.md) |

캐시 정리 기록: [`cache_cleanup.txt`](cache_cleanup.txt).

## 검증

측정 기기는 RTX 3070 Laptop 8GB입니다. 이 GPU는 다른 작업과 함께 씁니다.

**빌드·시험** (`/W4 /WX`, 자체 코드 경고 0)

| 항목 | 결과 |
|---|---|
| release·debug 빌드 | 통과 |
| debug 전체 시험 | 최종 리베이스 트리에서 1156/1156 통과(실패 0) |
| Steam Audio 3건 | 건너뜀(기존) |
| 지형 G-Buffer 시간 시험(제외 허용 항목) | 통과 |
| 라이선스 검사 | OK |
| Vulkan 검증 오류 | 0 |

**perf_gate** (`pathd_ms1`, 3회, 1080p, GPU 한가할 때)

| 장면 | p50 ms | p99 ms | 판정 |
|---|---|---|---|
| pathd_d12_player | 13.30 | 15.24 | PASS |
| pathd_d12_review_cam | 13.35 | 14.17 | PASS |
| ms1_coast_player | 4.40 | 5.28 | PASS |
| ms1_canyon_player | 1.96 | 2.58 | PASS |
| ms1_meadow_player | 2.57 | 3.58 | PASS |

release 빌드·perf_gate·0픽셀은 H-c2(`642f4a3`, VFS·릴리스 게이트·packs 변경) 반영 전 트리에서 쟀고, debug 전체 시험은 반영 후 트리에서 돌렸습니다.

MS1 3장면은 stage3 에셋이 없는 가벼운 장면이라 참고값입니다. 경로 D는 공식 에셋으로 쟀습니다.

GPU에 게임과 다른 워커의 시험이 함께 돌 때(배경 25~39%)는 새 빌드와 기준 빌드(`origin/main`) 모두 경로 D p50이 15.3~16.0 ms라 **FAIL**이었습니다. 같은 조건에서 두 빌드의 차이는 잡음 범위였습니다. 한가할 때 한 번은 새 빌드의 `ms1_canyon` p99/p50이 1.800으로 한도 1.8에 걸렸고, 최종 트리 재측정에서는 1.32였습니다.

**기본 경로 0 픽셀**: `biome_demo`, 경로 D `review_cam`·`player`의 1280×720 프레임 해시가 `origin/main`(`db9cd34`) 플레이어와 같습니다. 이후 main을 반영한 최종 빌드도 같은 해시입니다.

**예제 장면** (`ha_after`, 1080p): p50 5.28 ms, p99 6.35 ms, 검증 오류 0, 로그 오류 0.

**실제로 받은 CC0 에셋**

| 에셋 | 종류 | 크기 | 파일 | 삼각형 |
|---|---|---|---|---|
| `rogland_overcast` 2k | HDRI | 5.9 MB | 1 | |
| `forrest_ground_01` 2k | 텍스처 | 14.2 MB | 6 | |
| `rock_moss_set_01` 2k | 모델 | 3.3 MB | 5 | 63,127 |
| `tree_stump_01` 2k | 모델 | 11.4 MB | 5 | 41,046 |
| `boulder_01` 2k | 모델 | 13.5 MB | 5 | 66,122 |
| `overcast_soil_puresky` 1k | HDRI(EXR→HDR) | 5.0 MB | | |
