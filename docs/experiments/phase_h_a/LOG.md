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

<!-- RESULTS -->
