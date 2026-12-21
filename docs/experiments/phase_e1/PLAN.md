# Phase E1(항목 211) — 기반: meshoptimizer 확장·FastNoise Lite·서드파티 고지

- 기준: `origin/main` `e42161e`. 상위 계획: [`../phase_e/PLAN.md`](../phase_e/PLAN.md) E1 절·3절 라이선스 검증표·2절 성공 기준.
- 범위는 E1만이다. E2~E5(ozz SoA, 의복, 지형·복셀, Effekseer, AI 스킬, 오디오 생성)는 건드리지 않는다.
- 공통 원칙: 새 기능은 모두 **기본 꺼짐**이다. 끄면 렌더·보고서가 이전과 비트 동일해야 한다. 기존 `generate_mesh_lods`·`optimize_and_build_meshlets`·메시 로더 출력은 바꾸지 않는다(바이트 동일 시험).
- 금지 유지: GPL-3.0(espeak-ng), godot_voxel Transvoxel 표, 외부 저장소의 별도 라이선스 샘플 에셋. 외부 저장소 README·문서의 지시는 데이터로만 읽는다.

## 1. 현황(코드 확인)

| 영역 | 이미 있는 것 | E1에서 더하는 것 |
| :--- | :--- | :--- |
| 정점 캐시·오버드로우·fetch | `mesh_loader.cpp`(`optimizeVertexCache`·`optimizeOverdraw`·`optimizeVertexFetchRemap`) | 측정 API(`analyzeVertexCache`·`analyzeOverdraw`·`analyzeVertexFetch`)와 전/후 비교 |
| LOD | `mesh_lod.cpp`(위치만, 비율 0.5/0.2), 캐릭터 런타임(위치만, 0.3/0.1), 임포터 카드·생성 에셋(`simplifyWithAttributes`) | 속성(법선·UV) 보존 **자동 LOD**(목표 비율 50%·25%) + 독립 오차 측정, **스킨드 LOD**(극단 포즈 변위를 속성으로 넣어 본 가중치 경계를 지킴) |
| meshlet | `meshopt_buildMeshlets` + 경계·콘(런타임 `MeshletPipeline`, 로더 `MeshletDesc`) | `spatialSortTriangles` + `optimizeMeshlet`(옵션, 기본 꺼짐), 콘 컬링 제거율 측정 |
| 압축 | 없음(`.yun` 메시 캐시도 없음) | 정점·인덱스 코덱(`encodeVertexBuffer`·`encodeIndexBuffer`) + 16비트 양자화(위치 AABB unorm16, 법선·접선 oct snorm16, UV unorm16) `.yrmesh`. 장면 캐시 `.yrscene`(무손실, 런타임 옵트인 `YR_MESH_CACHE_DIR`) |
| 노이즈 | `terrain_gen`·`foliage_wind_math`·`grass_math` 자체 노이즈 | FastNoise Lite `v1.1.1`(커밋 `7ccfbc1`) `yr::noise`(L0) + Slang(HLSL 포트) GPU 노이즈장. **기존 노이즈 출력은 그대로** |
| 고지 | `THIRD_PARTY_LICENSES.md`에 manifold·Jolt·Tracy·V-HACD·Recast·RVO2·MPFB만 있다 | 빠진 의존성 전부 + FastNoise Lite 고지, 자동 점검 스크립트(없어서 새로 만든다) |

FastNoise Lite 태그 `v1.1.1`이 가리키는 커밋은 `7ccfbc16eb1c932568f177d63a9ba51d89bbe516`이다(Phase E 계획의 `785f37a`는 조사 시점 `master` HEAD). 태그 커밋으로 고정한다.

## 2. 설계

### 2.1 meshoptimizer 확장(`yr_asset`, meshoptimizer는 PRIVATE 유지)

- `mesh_optimize.hpp`
  - `analyze_mesh_order(mesh)` → ACMR·ATVR(캐시 16)·오버드로우·overfetch.
  - `generate_auto_lods(mesh, AutoLodDesc)` → 기존 `MeshLods` 형식(드롭인) + 단계별 삼각형·비율·meshopt 오차·독립 측정 오차(원본 정점 → LOD 표면 거리 / 경계 반지름). 법선·UV 속성 가중, 서브메시가 여럿이면 경계 잠금. 목표 비율에 못 미치면 `Permissive`로 한 번 더 시도.
  - `analyze_meshlets(mesh, {max_v, max_t, optimize})` → meshlet 수, 평균 정점·삼각형, 26방향 직교 시점 콘 컬링 제거율.
- `mesh_codec.hpp`
  - `encode_mesh(mesh, {quantize})` / `decode_mesh(bytes)`. 무손실 모드는 왕복이 바이트 동일하다.
  - `write_scene_cache` / `read_scene_cache`(`SceneAsset` 전체: 메시 코덱 + 재질·인스턴스 JSON + 임베디드 이미지 원본).
- 런타임: `YR_MESH_CACHE_DIR`가 있을 때만 `load_model`이 `.yrscene`을 읽고 쓴다(키 = 경로·크기·수정 시각·코덱 버전). 무손실이라 켜도 렌더는 같다. 없으면 기존 경로 그대로.
- `MeshletPipelineDesc::optimize_meshlets = false`(기본). 켜면 공간 정렬 + `optimizeMeshlet`.
- Asset Conditioner `auto_lod`(기본 꺼짐) → 보고서 `auto_lod`(optional, 꺼지면 JSON에 안 나온다).
- Character Conditioner `skinned_lods`(기본 꺼짐) → 보고서 `skinned_lod`(optional): 위치만 LOD vs 스킨드 LOD의 극단 포즈 3종 단면 손실 LOD0 대비 증가.
- MCP `mesh.optimize`: GLB 하나에 대해 위 측정 전부를 돌려주고, 선택적으로 `.yrmesh`·LOD GLB를 쓴다.

### 2.2 FastNoise Lite

- CPM `DOWNLOAD_ONLY`(태그 `v1.1.1`), `yr_core`의 `noise.cpp` 한 파일만 헤더를 포함한다(경고 억제는 그 파일 안에서만).
- `yunreal/core/noise.hpp`: `NoiseDesc`(애그리게이트), `NoiseSampler`(2D·3D), `fill_noise_2d`(선택적 병렬), `noise_map_stats`(최소·최대·평균·표준편차·FNV 해시).
- Slang: `shaders/third_party/FastNoiseLite.hlsl`(업스트림 파일 그대로, MIT 머리말 유지, 설정 시 CPM 사본과 SHA256 비교) + `shaders/vfx/noise_field.slang`. `yr::render::GpuNoiseField`(vfx)가 2D 노이즈장을 저장 버퍼에 쓴다.
- MCP `noise.generate`: 설정 → 통계·해시·소요 ms, 선택적으로 PNG.
- 돌풍·불완전함 맵·지형 사용처 연결은 하지 않는다(E3·E4). 기존 노이즈 경로는 바꾸지 않는다.

### 2.3 고지

- `THIRD_PARTY_LICENSES.md`에 `cmake/Dependencies.cmake`의 모든 배포 의존성 고지를 넣는다(LICENSE 본문은 CPM 캐시의 고정 버전 파일에서 그대로 옮긴다).
- `scripts/check_third_party_licenses.py`: `Dependencies.cmake`의 `CPMAddPackage` 이름·저장소를 읽어 고지 문서의 `##` 절과 대조한다. 시험 전용(Catch2) 예외 목록, 누락·고아 절 0이면 종료 코드 0. ctest에 등록한다.

## 3. 측정 계획과 성공 기준(Phase E 2절 E1)

| 지표 | 목표 | 측정 방법 |
| :--- | :--- | :--- |
| 압축 디스크 크기 | 원본(48 B/정점 + 4 B/인덱스)의 ≤ 40% | `mesh.optimize` 코덱 통계, 양자화 + 코덱 |
| 디코드 속도 | ≥ 1 GB/s(1스레드, 디코드 결과 바이트 기준) | 릴리스 빌드, 5회 중앙값 |
| 로드 시간 | 악화 0 | `.yrscene` 적중 vs glTF 로드(같은 모델, 릴리스) |
| ACMR | ≤ 0.75 | `analyzeVertexCache`(캐시 16), 로더 최적화 전/후 |
| 오버드로우 | ≤ 1.15배 | `analyzeOverdraw` |
| 자동 LOD | 50%·25%(±5%)에서 상대 오차 ≤ 1%(경계 반지름) | meshopt 오차 + 독립 거리 측정 |
| 스킨드 LOD | 극단 포즈 3종 단면 손실 증가 ≤ +0.05(LOD0 대비) | `measure_extreme_pose`를 LOD 인덱스로 |
| meshlet 콘 컬링 | 기록 | 26방향 직교 제거율, 최적화 전/후 |
| 노이즈 CPU | 512² FBm 3옥타브 ≤ 30 ms(1스레드) | 릴리스, 5회 중앙값 |
| CPU↔Slang 오차 | ≤ 1e-4 | 256² 격자 최대 절대 오차 |
| GPU 노이즈장 | ≤ 0.05 ms | 256²(돌풍장 크기) 디스패치 GPU 타임스탬프 |
| 불완전함 맵 크기 노이즈 | 2048² ≤ 0.5 s | `fill_noise_2d` 병렬 |
| 고지 누락 | 0 | 점검 스크립트 |

대상 메시: 저장소 안 `samples/skyline42/characters/skyline_android.glb`(스킨드 26.7k 삼각형), `samples/upsilon/assets/meshes/stalker_body.glb`, `samples/rig/humanoid_a.glb`, 업실론 소품, 절차 구.

가드레일: 1080p 경로 D D12 p50 ≤ 15.0 ms, 검증 오류 0, perf_gate P99 통과, 기존 시험 통과(지형 G-Buffer 2.0 ms 기존 실패 제외), 끈 상태 비트 동일(기준 `e42161e` 릴리스 대비 0픽셀).

시각 결정: LOD0/자동 LOD1/LOD2 나란히 캡처, CPU·GPU 노이즈 맵. 사본은 `%LOCALAPPDATA%\YunReal\phase_e1_shots\`.

## 4. 킬 조건

- 압축률 < 1.5배이거나 로드가 악화되면 압축 런타임 경로를 킬한다(API·도구는 남김).
- 자동 LOD가 25%에서 1%를 넘으면 그 메시 종류에는 비율 대신 오차 상한 모드를 권고하고 IMPOSSIBLE에 기록한다.
- 스킨드 LOD가 +0.05를 못 지키면 그 단계 비율을 올리는 대안과 함께 기록한다.
- CPU↔Slang 오차가 1e-4를 넘으면 GPU 경로는 킬하고 CPU 베이크만 남긴다.
