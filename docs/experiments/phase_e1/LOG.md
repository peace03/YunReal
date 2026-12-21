# Phase E1(항목 211) 결과 — meshoptimizer 확장·FastNoise Lite·서드파티 고지

- 기준: `origin/main` `e42161e`. 계획: [`PLAN.md`](PLAN.md). 미달 기록: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 도구: [`tools/e1_measure.py`](tools/e1_measure.py)(MCP `mesh.optimize`·`noise.generate`·LOD 캡처), [`tools/bit_identity.py`](tools/bit_identity.py), [`tools/skinned_lod_capture.py`](tools/skinned_lod_capture.py), [`scripts/check_third_party_licenses.py`](../../../scripts/check_third_party_licenses.py), `scripts/perf_gate.py`.
- 원자료: [`results/`](results/)(`e1_summary.json`, `e1_measure.results.json`, `bit_identity.json`, `skinned_lod_capture.json`, `perf_gate_{new,base}.txt`). 캡처: [`shots/`](shots/).
- 측정 환경: RTX 3070 Laptop급 GPU, 릴리스(RelWithDebInfo) 빌드, 다른 워커 없음. 타이밍은 디버그 전체 시험이 끝난 뒤 조용한 상태에서 다시 쟀다. perf_gate 배경 GPU 사용률 `bg`는 모든 실행에서 0%.

## 1. 결론

| 지표(PLAN 3절) | 목표 | 결과 | 판정 |
| :--- | :--- | :--- | :--- |
| 압축 디스크 크기(양자화 + 코덱) | 원본의 ≤ 40% | **18.7~39.7%**(메시 6종) | 통과 |
| 디코드 속도(1스레드) | ≥ 1 GB/s | 무손실 **1.06~2.42 GB/s**, 양자화 **1.26~1.78 GB/s**(13 KB 소품 1종만 0.90) | 부분 통과(IMPOSSIBLE 3) |
| 로드 시간 | 악화 0 | `.yrscene` 파일 읽기가 glTF 로드보다 **1.9~6.3배 빠름**(스킨드 28.4 → 5.6 ms) | 통과 |
| ACMR(캐시 16) | ≤ 0.75 | 매끈한 메시 **0.71**. 하드 서피스 1.16~1.94(하한 V/T에 붙음, ATVR 1.00~1.02) | 부분 통과(IMPOSSIBLE 1) |
| 오버드로우 | ≤ 1.15배 | **1.00~1.08** | 통과 |
| 자동 LOD 50%·25% 오차 ≤ 1% | 경계 반지름 1% | 매끈한 메시 **0.08~0.31%**. 저폴리 하드 서피스는 25~100% → 오차 상한 모드 추가 | 부분 통과(IMPOSSIBLE 2) |
| 스킨드 LOD 극단 포즈 손실 증가 | ≤ +0.05 | 위치만 **+0.0854(미달)** → 스킨드 **+0.0320** | 통과 |
| meshlet 콘 컬링 | 기록 | 9.28% → 9.30%(최적화 효과 없음) | 기록 |
| 노이즈 CPU 512² FBm3(1스레드) | ≤ 30 ms | **13.3 ms**(중앙값 7회), 단위 시험 최솟값 13.0 ms | 통과 |
| CPU↔Slang 오차 | ≤ 1e-4 | 최대 **1.6e-5**(6설정) | 통과 |
| GPU 노이즈장 256² | ≤ 0.05 ms | **0.0095 ms** | 통과 |
| 노이즈 2048²(불완전함 맵 크기) | ≤ 0.5 s | 16스레드 **30.1 ms**, 1스레드 205.8 ms | 통과 |
| 고지 누락 | 0 | 이전 **20건** → **0건** | 통과 |

가드레일:

| 항목 | 기준 | 결과 |
| :--- | :--- | :--- |
| 경로 D D12 1080p p50 | ≤ 15.0 ms | player **13.58** / review_cam **13.27 ms**(perf_gate 3회). 같은 시각 기준 `e42161e` 13.31 / 13.35 ms |
| perf_gate P99 | 통과 | **PASS**(player p99 17.33, review_cam 14.65 ms, 예산 25 ms). 기준 16.13 / 15.71 ms |
| 검증 오류 | 0 | perf_gate·측정·캡처·비트 동일 모두 **0** |
| 기능 끔 = 비트 동일 | 0픽셀 | 기준 대 새 릴리스 14장 + 재실행 14장 + 메시 캐시 켬 8장 = **36쌍 모두 0픽셀** |
| 기존 시험 | 통과(지형 G-Buffer 2.0 ms 제외) | 디버그 전체 **937/939**. 실패 2건 = 제외 대상 지형 G-Buffer(#826) + 스트리밍 3 ms 시간 시험(#896, 병렬 작업 중 1회 실패 → 단독 재실행 3회 통과) |

## 2. 구현 요약

모든 새 기능은 기본 꺼짐이다. 기존 `generate_mesh_lods`·`optimize_and_build_meshlets`·로더 출력·기존 노이즈 경로는 바꾸지 않았다.

| 영역 | 추가 | 켜는 방법 |
| :--- | :--- | :--- |
| 정점 순서 분석 | `analyze_mesh_order`(ACMR·ATVR·오버드로우·overfetch), `optimize_mesh_order` | API·MCP `mesh.optimize` |
| 자동 LOD | `generate_auto_lods`: 법선·UV 속성 가중 `simplifyWithAttributes`, 서브메시 경계 잠금, 비율 미달 시 `Permissive` 재시도, 독립 표면 거리 측정(격자 가속 점-삼각형 거리). **오차 상한 모드** `max_error`(이번 측정 뒤 추가, IMPOSSIBLE 2) | Asset Conditioner `auto_lod`, MCP `mesh.optimize`(`ratios`, `max_error`, `lod_glb_dir`) |
| 스킨드 LOD | `animation::generate_skinned_lods`: 극단 포즈(최대 9개) LBS 변위를 크기로 나눠 속성으로 넣고 법선과 함께 단순화. `measure_skinned_lods`로 위치만 LOD와 비교 | Character Conditioner `skinned_lods`, 런타임 `YR_SKINNED_LOD=1` |
| meshlet | `MeshletPipelineDesc::optimize_meshlets`(공간 정렬 + `optimizeMeshlet`), `analyze_meshlets`(26방향 콘 제거율) | 플래그(기본 `false`) |
| 압축 | `.yrmesh` 블롭(무손실 = `encodeVertexBuffer` + `encodeIndexSequence`, 왕복 바이트 동일 / 양자화 = 위치 unorm16·법선·접선 oct snorm16·UV unorm16 + `encodeIndexBuffer`), 장면 캐시 `.yrscene` | 런타임 `YR_MESH_CACHE_DIR`(무손실, `YR_MESH_CACHE_QUANTIZE=1`이면 양자화) |
| 노이즈 | `yr::noise`(L0 `yr_core`): FastNoise Lite v1.1.1(`7ccfbc1`) 래퍼, `fill_noise_2d`(행 띠 병렬, 결과 동일), `noise_map_stats`(FNV 해시). Slang `noise_field.slang` + `render::GpuNoiseField` | API·MCP `noise.generate` |
| 고지 | `THIRD_PARTY_LICENSES.md` 21개 절 추가, `scripts/check_third_party_licenses.py`(ctest `third_party_licenses_check`·`_selftest`) | 시험에서 상시 |

## 3. 메시 측정(릴리스, `mesh.optimize` 7회 중앙값)

### 3.1 정점 순서(파일 순서 → 엔진 로더 뒤)

| 메시 | 정점 / 삼각형(메시 수) | ACMR | ATVR | 오버드로우 | overfetch |
| :--- | :--- | :--- | :--- | :--- | :--- |
| skyline_android(스킨드) | 13,380 / 26,756 (1) | 1.423 → **0.712** | 2.846 → 1.424 | 1.144 → **1.081** | 1.236 → 1.282 |
| humanoid_a | 20,994 / 41,984 (1) | 1.111 → **0.709** | 2.223 → 1.418 | 1.114 → **1.028** | 1.000 → 1.229 |
| stalker_body | 3,990 / 3,338 (14) | 1.648 → 1.215 | 1.385 → **1.018** | 1.092 → 1.032 | 1.000 → 1.000 |
| pressure_door_frame | 532 / 420 (8) | 1.893 → 1.269 | 1.535 → **1.002** | 1.036 → 1.000 | 1.000 → 1.000 |
| valve_wheel | 432 / 376 (3) | 1.915 → 1.160 | 1.675 → **1.010** | 1.000 → 1.000 | 1.000 → 1.000 |
| terminal_console | 240 / 124 (9) | 2.363 → 1.935 | 1.217 → **1.000** | 1.000 → 1.000 | 1.000 → 1.000 |

- 로더(기존 코드)는 정점 캐시·오버드로우·fetch 순으로 최적화한 뒤 meshlet 순서로 인덱스를 다시 묶는다. 그래서 스킨드 메시의 overfetch가 1.0 → 1.23~1.28로 오른다(meshlet 지역성과 맞바꿈, 기존 동작 그대로).
- 하드 서피스의 ACMR은 고유 정점 수 / 삼각형 수(평면 셰이딩으로 정점이 갈라짐) 아래로 내려갈 수 없다. ATVR 1.00~1.02는 각 정점을 거의 한 번만 변환한다는 뜻이다(IMPOSSIBLE 1).

### 3.2 자동 LOD(목표 50%·25%, 오차 = LOD0 정점에서 LOD 표면까지 표본 거리 최댓값)

비율 모드(기본):

| 메시 | LOD1 삼각형(비율) / 오차 | LOD2 삼각형(비율) / 오차 | Permissive |
| :--- | :--- | :--- | :--- |
| skyline_android | 13,378 (50.0%) / **0.15%**(1.6 mm) | 6,688 (25.0%) / **0.31%**(3.4 mm) | 아니오 |
| humanoid_a | 20,992 (50.0%) / **0.08%**(0.8 mm) | 10,496 (25.0%) / **0.11%**(1.2 mm) | 아니오 |
| stalker_body | 1,684 (50.4%) / 42%(89 mm) | 826 (24.7%) / 100%(166 mm) | 예 |
| pressure_door_frame | 210 (50.0%) / 75%(240 mm) | 98 (23.3%) / 100%(1,233 mm) | 예 |
| valve_wheel | 188 (50.0%) / 11%(40 mm) | 94 (25.0%) / 25%(53 mm) | 예 |
| terminal_console | 62 (50.0%) / 92%(697 mm) | 22 (17.7%) / 100%(752 mm) | 예 |

오차 상한 모드(`max_error` 0.01, 각 메시 경계 반지름의 1%):

| 메시 | LOD1 | LOD2 |
| :--- | :--- | :--- |
| skyline_android·humanoid_a | 비율 모드와 같음(상한이 걸리지 않음) | 같음 |
| stalker_body | 2,686 (80.5%) / 1.45%(14.8 mm) | 2,686 (80.5%) / 1.45% |
| pressure_door_frame | 262 (62.4%) / 1.16%(23.5 mm) | 258 (61.4%) / 1.16% |
| valve_wheel·terminal_console | 100%(줄일 수 있는 삼각형 없음) | 100% |

- 오차는 백분율이 경계 반지름(메시별) 대비, 괄호가 미터 환산이다. 상한 모드의 독립 측정값(1.16~1.45%)이 상한 1%를 조금 넘는 것은 meshopt 내부 오차(이차 오차 근사)와 표본 거리의 정의 차이다.
- LOD 생성 + 독립 측정 시간: 스킨드 311 ms, humanoid 232 ms, 소품 12~113 ms(에셋 조건화 시점 1회).
- 캡처(1920×1080, 왼쪽부터 LOD0·1·2): `e1_lod_skyline_android_{lit,normal}.jpg`·`_close_*`(가까이)는 25%에서도 실루엣·법선 차이가 거의 없다. `e1_lod_stalker_body_lit.jpg`는 비율 모드 25%에서 골반 상자·발이 뭉개지고, `e1_lod_stalker_body_capped_lit.jpg`(상한 모드)는 모양을 지킨다.

### 3.3 스킨드 LOD(Skyline 안드로이드, 극단 포즈 3종 단면 손실)

| 포즈 | LOD0 | 위치만 LOD1 / LOD2(기존 런타임) | 스킨드 LOD1 / LOD2 |
| :--- | ---: | :--- | :--- |
| qa_overhead_twist | 0.1854 | 0.2092 / 0.2423 | 0.2018 / 0.1743 |
| qa_deep_squat | 0.4232 | 0.3867 / 0.4676 | 0.4070 / 0.4552 |
| qa_cross_twist | 0.4576 | 0.4781 / 0.5430 | 0.4663 / 0.4535 |
| **LOD0 대비 최대 증가** | | **+0.0854(미달)** | **+0.0320(통과)** |

- 삼각형 수는 두 방식이 같다(26,756 / 8,026 / 2,674, 비율 0.3·0.1). 생성 시간 146 ms(릴리스, 캐릭터 로드 1회).
- 런타임 `YR_SKINNED_LOD=1`(Skyline 42 D1-a, 군중 24명 + 안드로이드 2명): 켬·끔 각각 재실행 0픽셀(결정적). 켬 대 끔은 105,958픽셀이 다르고 8 LSB를 넘는 픽셀은 946개(최대 42) — 먼 캐릭터의 LOD 실루엣 차이만이다(하늘·바닥 0픽셀). [`shots/e1_skinned_lod_d1a_crop.jpg`](shots/e1_skinned_lod_d1a_crop.jpg)(왼쪽 끔, 가운데 켬, 오른쪽 차이 ×8).

### 3.4 meshlet(64정점·124삼각형)

| 메시 | meshlet 수(일반 → 최적화) | 콘 컬링 제거율(26방향 평균) |
| :--- | :--- | :--- |
| skyline_android | 290 → 290 | 9.28% → 9.30% |
| humanoid_a | 434 → 435 | 25.81% → 25.89% |
| stalker_body | 71 → 71 | 1.67% → 1.61% |
| 소품 3종 | 13·9·9 → 같음 | 3.38%·10.81%·0% → 같음 |

로더가 이미 정점 캐시 순서로 정렬한 메시에 `spatialSortTriangles` + `optimizeMeshlet`을 더해도 콘 제거율은 ±0.1%p 안이다. 그래서 `optimize_meshlets`는 기본 꺼짐으로 두고 측정 API만 남긴다(켜도 모든 삼각형이 남는 시험 있음).

### 3.5 압축·로드

| 메시 | 엔진 바이트(48 B/정점 + 4 B/인덱스) | 무손실 | 양자화 | 무손실 디코드 | 양자화 디코드(수정 전 → 뒤) | glTF 로드 → `.yrscene` 파일 읽기 |
| :--- | ---: | ---: | ---: | ---: | :--- | :--- |
| skyline_android | 963,312 B | 44.8% | **19.7%** | 1.52 GB/s | 0.93 → **1.26 GB/s** | 28.37 → **5.58 ms** |
| humanoid_a | 1,511,520 B | 43.1% | **18.7%** | 1.67 GB/s | 1.03 → **1.37 GB/s** | 40.62 → **6.41 ms** |
| stalker_body | 231,576 B | 64.1% | **30.4%** | 2.42 GB/s | 1.26 → **1.78 GB/s** | 3.26 → **1.74 ms** |
| pressure_door_frame | 30,576 B | 39.6% | **24.8%** | 1.59 GB/s | 0.99 → **1.41 GB/s** | 1.07 → **0.32 ms** |
| valve_wheel | 25,248 B | 30.5% | **19.8%** | 2.04 GB/s | 1.14 → **1.69 GB/s** | 0.61 → **0.24 ms** |
| terminal_console | 13,008 B | 46.8% | **39.7%** | 1.06 GB/s | 0.71 → 0.90 GB/s | 0.55 → **0.29 ms** |

- 1차 측정에서 양자화 디코드가 4종에서 1 GB/s 아래였다. `meshopt_decodeFilterOct`가 이미 단위 길이로 정규화하므로 정점마다 하던 `sqrt`·나눗셈 재정규화를 빼고 역양자화 스케일을 미리 곱하도록 고쳤다(오차 시험 그대로 통과). 남은 1종은 IMPOSSIBLE 3.
- 메모리 안 `.yrscene` 디코드(재질·인스턴스 포함): 0.02~0.71 ms. 파일 읽기 시간과의 차이는 파일 I/O다.
- 런타임 캐시(`YR_MESH_CACHE_DIR`): 우프실론 v2·v3에서 처음 실행(쓰기, 파일 13·14개)과 두 번째 실행(읽기) 모두 캐시 끔과 **0픽셀**.
- 킬 조건(압축률 < 1.5배 또는 로드 악화): 해당 없음. 양자화는 2.5~5.3배, 로드는 빨라졌다.

## 4. 노이즈 측정

| 항목 | 결과 |
| :--- | :--- |
| 512² OpenSimplex2 FBm3, 1스레드 | 13.3 ms(MCP 7회 중앙값), 단위 시험 최솟값 13.0 ms(디버그 69.5 ms) |
| 2048² 같은 설정 | 16스레드 30.1 ms / 1스레드 205.8 ms, 해시 동일(`47431e14aaef51f1`) |
| 6설정 512² 1스레드 | value 3.3, cellular 8.8, opensimplex2 FBm3 12.9, opensimplex2s ridged 17.4, perlin FBm5 18.2, value_cubic ping-pong 32.3 ms |
| Slang GPU vs CPU(256², 6설정) | 최대 절대 오차 2.3e-6~1.6e-5 |
| GPU 256² 디스패치 | 0.0059~0.0129 ms, 돌풍장 크기 FBm3 최솟값 0.0095 ms |

- 업스트림 HLSL 포트(`shaders/third_party/FastNoiseLite.hlsl`)를 수정 없이 Slang으로 컴파일했다. 설정 시점에 CPM 사본과 SHA-256(줄바꿈 정규화 뒤)을 비교해 어긋나면 설정이 실패한다. `.gitattributes`로 그 폴더의 줄바꿈 변환을 끈다.
- 캡처: [`shots/e1_noise_sheet.jpg`](shots/e1_noise_sheet.jpg)(6설정, CPU 맵, 각 해시·ms), 개별 `e1_noise_*.png`.
- 돌풍·불완전함 맵·지형 연결은 하지 않았다(E3·E4). 기존 `terrain_gen`·`foliage_wind_math`·`grass_math` 노이즈는 그대로다.

## 5. 고지

- `THIRD_PARTY_LICENSES.md`에 glm·spdlog·flecs·glaze·Taskflow·vk-bootstrap·NVRHI·SDL3(zlib)·fastgltf·meshoptimizer·stb·quickjs-ng·NVIDIA FLIP(BSD-3)·ozz-animation·miniaudio(MIT-0)·FreeType(FTL)·Dear ImGui·ImGuizmo·FastNoise Lite 절을 고정 버전 CPM 캐시의 LICENSE 전문으로 추가했다. 소스에 없는 두 구성 요소, fastgltf가 받는 simdjson 5.3.0(Apache 2.0)과 Vulkan SDK의 Slang(Apache 2.0 + LLVM 예외), 는 출처·URL로 적었다.
- `scripts/check_third_party_licenses.py`: `Dependencies.cmake`의 `CPMAddPackage` 26개(+ 추가 필수 2, 시험 전용 Catch2 제외)를 고지 `##` 절과 대조하고, 본문(전문 또는 URL) 유무, 어떤 의존성에도 맞지 않는 고아 절(허용 목록: Pluh VFX 설계 참고·MPFB2 에셋)을 찾는다. `e42161e` 문서에 돌리면 **20건 누락**, 지금은 **0건**. `--self-test` 5사례.
- 금지 사항 유지: GPL-3.0(espeak-ng)·Transvoxel 표·외부 저장소 샘플 에셋 없음. FastNoise Lite는 코드(MIT)만 쓴다.

## 6. 비트 동일·perf_gate·시험

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), 1080p `lit`, 48프레임): 기준 `e42161e` 릴리스 대 새 릴리스 — 경로 D D12(player, review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c·D1-d 각 2시점 14장 + 새 재실행 14장 + 메시 캐시 쓰기·읽기 대 끔 8장 = **36쌍 모두 0픽셀**. 기준 실행 파일은 작업 트리 밖 임시 worktree(`e42161e`)에서 빌드했다.
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회, 검증 레이어 켬): 새 player p50 13.58 / p99 17.33, review_cam 13.27 / 14.65 ms, **PASS**, `validation_errors 0`, 정상 상태 새 파이프라인 0. 같은 시각 기준 13.31 / 16.13, 13.35 / 15.71 ms. 렌더가 비트 동일하므로 차이는 실행 간 흔들림이다. [`results/perf_gate_new.txt`](results/perf_gate_new.txt), [`results/perf_gate_base.txt`](results/perf_gate_base.txt)
- 경로 D 에셋은 `prepare_path_d.ps1` + D7~D12 체인으로 git 제외 폴더에 다시 만들어 쟀고 지웠다. 체인이 다시 저장한 장면 파일 6개는 되돌렸다.
- 새 시험: `[noise]`(core 3사례, anim_vfx GPU 1사례), `[e1]` asset 7사례(3,260 단언), meshlet 1, anim_vfx 스킨드 LOD 1, ai_bridge 2, runtime `[mesh_cache]` 1, ctest 고지 2건. 릴리스·디버그 모두 통과.
- 디버그 전체(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **939건 중 937건 통과**. #826 지형 G-Buffer 예산은 제외 대상 기존 실패. #896 스트리밍 커밋 < 3 ms는 경로 D 에셋 생성·비트 동일 측정을 동시에 돌리던 때 1회 실패했고, 단독 재실행 3회 모두 통과(11.95~12.15 s). 이 전체 실행 뒤 바꾼 코덱 역양자화·`max_error`는 디버그 재빌드 뒤 `yr_asset_tests` 전체(95사례), ai_bridge `[e1]`·`[tools_meta]`, runtime `[mesh_cache]`로 다시 확인했다.
- 경고 없는 빌드(`/W4 /WX`): 릴리스·디버그 전체에서 프로젝트 코드 경고 0.

## 7. 캡처(사본 `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\`)

| 파일(절대 경로) | 내용 |
| :--- | :--- |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\e1_lod_skyline_android_lit.jpg`(`_normal`, `_close_*`) | 스킨드 안드로이드 LOD0 / 50% / 25% 나란히 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\e1_lod_stalker_body_lit.jpg`(`_normal`, `_close_*`) | 스토커 비율 모드: 25%에서 형태 붕괴 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\e1_lod_stalker_body_capped_lit.jpg`(`_normal`, `_close_*`) | 스토커 오차 상한 모드: 80.5%에서 형태 유지 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\e1_skinned_lod_d1a_crop.jpg`(`_off`, `_on`) | D1-a 군중 위치만 LOD vs 스킨드 LOD, 차이 ×8 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e1_shots\e1_noise_sheet.jpg`(+ `e1_noise_*.png` 6장) | FastNoise Lite 6설정 |

같은 파일이 [`shots/`](shots/)에 커밋되어 있다. `e1_lod_skyline_android_capped_*`는 상한이 걸리지 않아 비율 모드와 같다.

## 8. 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_e1/tools/e1_measure.py
python -P docs/experiments/phase_e1/tools/skinned_lod_capture.py
# 끈 상태 비트 동일(기준 e42161e 릴리스 실행 파일, 경로 D 에셋 준비 뒤)
python -P docs/experiments/phase_e1/tools/bit_identity.py --base <e42161e yunreal_player.exe>
python scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam
python scripts/check_third_party_licenses.py
```

## 9. 남은 문제

1. 하드 서피스 저폴리 메시는 비율 LOD가 맞지 않는다. Asset Conditioner `auto_lod`는 지금 비율 모드만 쓴다. 메시 종류에 따라 `max_error`를 기본으로 쓸지는 E2 이후 에셋 파이프라인 결정 대상이다(IMPOSSIBLE 2).
2. `.yrscene` 캐시는 옵트인 환경 변수다. 기본 경로로 바꾸려면 캐시 무효화(소스 변경·코덱 버전)와 디스크 위치 정책이 필요하다.
3. GPU 노이즈장은 유틸·시험·API까지이며 렌더 패스에 연결하지 않았다(돌풍·불완전함 맵은 E3·E4).
4. 스킨드 LOD는 `qa_*` 극단 포즈 클립이 있는 캐릭터에서만 작동한다. 없으면 기존 위치만 LOD로 돌아간다.
