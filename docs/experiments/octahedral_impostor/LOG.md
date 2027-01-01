# 팔면체 임포스터 작업 기록

## 기준 구현 조사

`origin/main`의 `8682bce8`에는 식생과 `FoliageSpecies.placements` 소품용 반팔면체 임포스터가 있다. `foliage_impostor.cpp`는 메시를 로딩 시 8×8 셀에 렌더링해 알베도·커버리지와 법선·잎 두께를 굽고, 셀 안에서 패딩과 밉을 생성한다. `foliage_impostor.slang`은 카메라 쿼드당 삼각형 2개를 사용하고, 주변 3뷰를 무게에 따라 픽셀마다 선택해 TAA로 합성한다. 그림자는 3뷰 커버리지를 직접 혼합한다. 법선과 잎 두께는 지연 조명에 전달된다. 메시 LOD0·LOD1 및 임포스터는 디더로 교차 전환하며 GPU 컬링과 간접 인스턴스 드로를 사용한다.

베이크의 D32 깊이는 가시 표면을 선택하는 임시 버퍼다. 기존 아틀라스에 깊이가 없으며 카메라와 CSM 모두 쿼드 평면의 깊이를 기록한다. 오프라인 내보내기와 별도의 식생 메시 LOD2는 기준 구현에 없다.

## 변경

- `YR_IMPOSTOR_PDO=1`에서 뷰 셀마다 커버리지와 셀 기준 법선·잎 두께·선형 깊이를 굽는다. 기존 알베도는 RGBA8이고, 새 표면 텍스처는 RGBA16F다. 셀 밖 샘플을 제한하고, 컬러 패딩과 커버리지 가중 밉을 유지한다.
- 카메라 패스는 픽셀마다 기존 3뷰 무게로 한 뷰를 선택하고, 두 번 깊이를 재표본화하여 시차와 픽셀 깊이를 계산한다. 복원한 world 위치를 모션 벡터에도 쓴다. CSM은 세 뷰의 깊이를 커버리지와 barycentric 무게로 합친다. 법선과 잎 두께는 기존 태양광·GI·투과 조명 경로가 사용한다.
- `tools/impostor/bake.py`는 glTF/GLB 한 개를 플레이어의 헤드리스 베이크로 처리한다. 기본 8×8이며 `--grid 12`도 지원한다. 출력은 선형 알베도·커버리지, 법선·잎 두께, 선형 깊이 파일과 메타 JSON이다. 런타임은 장면 지오메트리에서 아틀라스를 굽는다.
- 메시 LOD0·LOD1에서 임포스터로 넘어가는 디더와 GPU 간접 드로를 재사용했다. 별도 메시 LOD2 슬롯은 ECS·렌더 공개 계약의 변경이 필요하므로 워커 오너십 범위에 포함하지 않았다.

## 베이크 및 대상 시험

- 기준의 MSVC Debug와 작업 트리의 Debug·RelWithDebInfo 빌드 성공. 작업 트리 자체 C++ 경고 0건. 기본, PDO 8×8, PDO 12×12의 총 27개 셰이더 진입점을 Slang으로 컴파일하고 Vulkan 1.3 대상으로 SPIR-V를 검증했다.
- PDO 8×8·12×12의 8방향 실루엣 시험 통과. PDO를 켠 CSM 교차 전환, 줄기 밑 접합, 역광 투과 시험 3개도 통과했다.
- 저장소의 `water_pump.glb`로 1024²·1536² 오프라인 아틀라스를 각각 내보냈다. 두 실행에서 Vulkan 검증 레이어가 활성이고 오류는 0건이었다. 커버리지가 양수인 텍셀은 8×8에서 302,761개, 12×12에서 681,683개였다. 정규화 선형 깊이 범위는 각각 0.00333~0.90283, 0.00319~0.90186이었다. 시험 소품은 NVIDIA SimReady의 CC BY 4.0 에셋으로, 기존 [크레딧](../simready/play.strings.json)을 따른다. 숲은 시험 스크립트에서 작성한 침엽수 메시를 사용했다.
- 기본 경로 관련 CTest는 첫 실행에서 18개 중 17개 통과. `Runtime: character walks on a glTF mesh collider, through MASK foliage, and scripts query it`의 `load_scene_file` 실패는 SDK 도구가 없던 기준 `8682bce8`에서도 같은 위치에서 재현됐다. 작업 트리의 SDK를 잠금 파일대로 설치한 뒤 전체 CTest 구간에서 이 케이스가 통과했다.

## 기본 설정의 화면 회귀

`compare_existing.py`로 `8682bce8` Debug와 작업 트리 Debug를 비교했다. PDO 설정을 비우고 640×360에서 8프레임 캡처한 `lit` RGB를 픽셀 단위로 대조했다. PBR Spheres, FX Showcase, Sound Cues, Biome Demo, Arena, Upsilon Core, Upsilon V2, Upsilon V3, Elevator Deck A 모두 차이 0px였다. 두 빌드에서 각각 Vulkan 검증 레이어가 활성이고 오류는 0건이었다.

## 원경 숲 실측

RTX 3070 Laptop GPU 8 GiB, 드라이버 621.47, RelWithDebInfo, High, 실제 렌더 해상도 1920×1080에서 측정했다. 고정 카메라와 동일한 배치 2,500개를 사용했다. 조건당 워밍업 600프레임 후 300프레임을 수집했다.

| 화면 표현 | 프레임 p50 | 프레임 p99 | 식생 G-Buffer 삼각형 | 장치 로컬 VRAM |
| --- | ---: | ---: | ---: | ---: |
| 원본 3D 메시 | 5.95 ms | 6.22 ms | 4,660,000 | 430.98 MiB |
| 8×8 팔면체 임포스터 + PDO | 5.19 ms | 5.47 ms | 5,000 | 447.04 MiB |

삼각형은 GPU 가시 카운터와 메시당 1,864개·임포스터당 2개를 곱한 식생 G-Buffer 제출 수다. 두 조건 모두 가시 인스턴스는 2,500개이고 그림자 캐스터 카운터는 1,627이었다. 성능 측정은 검증 레이어를 끄고 수행했다. 검증 레이어를 켠 별도 1080p 실행에서 두 조건 모두 Vulkan 오류 0건이었다.

비교 시트와 프로파일은 `%LOCALAPPDATA%\YunReal\impostor\sheet\forest_comparison.png`, `profile.json`, `validation_profile.json`, `impostor-regression.json`에 있다. 시트의 위쪽은 전체 프레임이고 아래쪽은 같은 영역을 확대해 줄기와 그림자를 대조한다.

## 스킬 문서 검증

`skills_sync.py --check` 통과. `skills_lint.py` 오류·경고 0건. 두 `SKILL.md` 모두 80줄 이하다.

## 전체 Debug CTest

1,314개 전 범위를 13개 구간으로 한 번 실행했다. 각 구간은 GPU 잠금을 획득하고 kill-on-close 잡에 넣어 실행했다. 최초 실행은 1,277개 통과, 33개 실패, 4개 건너뜀이었다. 당시 작업 공간에 SDK 도구가 없었으며, 기존 `sdk/ts/package-lock.json`으로 `esbuild` 0.25.12와 TypeScript를 설치한 뒤 실패한 33개를 모두 다시 실행해 통과했다. 최종 집계는 1,310개 통과, 4개 건너뜀(Steam Audio 3개, VFX 플립북 1개)이다.
