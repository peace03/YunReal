# 실험 C — 거리별 LOD, BC5/BC7 텍스처 압축, MCP 재질 경고 프로토타입

- 브랜치: `peace03/experiment-c-lod-bc-compression` (기준 커밋 `fd307a8`)
- 측정일: 2026-12-08
- 환경: RTX 3070 Laptop (드라이버 621.47), Windows 11, Vulkan SDK 1.4.363.1
- 주의: 측정 중 Unity 에디터와 셰이더 컴파일러가 실행 중인 PC였습니다(시작 시점 GPU 사용률 0%). 절대 시간은 참고값이며 OFF/ON 비율을 우선해서 보십시오.

## 1. 요약

| 목표 | 결과 | 판정 |
| --- | --- | --- |
| 3단계 거리 LOD (G-Buffer + CSM) | 삼각형 −73.1%, GPU 전체 −61% | 달성 |
| BC5/BC7 업로드 + DDS/KTX2 | DDS(DX10)만 지원, KTX2 미지원 | 달성 (컨테이너는 DDS 하나) |
| VRAM 4배 이상 절감 | **3.999배** | **미달 (근소)** |
| MCP 재질 경고 노출 | `scene.inspect`·`material.write`·`asset.apply`·`scene.patch`·`scene.load` | 달성 |
| 기존 테스트 + 신규 회귀 테스트 | Debug 587/587 통과 | 달성 |
| Vulkan 검증 에러 0건 / 60 FPS 예산 | 0건 / arena 샘플 GPU 2.19 ms | 달성 |

## 2. 거리별 LOD

### 2.1 구현

| 항목 | 내용 | 위치 |
| --- | --- | --- |
| LOD 생성 | meshoptimizer 단순화, 정점 버퍼 공유, LOD1/2 인덱스를 인덱스 버퍼 뒤에 추가 (목표 50% / 20%, 2,000 삼각형 미만은 생략, 서브메시가 2개 이상이면 경계 고정) | `engine/asset/src/mesh_lod.cpp:8` |
| 생성 시점 | 모델 준비 단계에서 생성, GPU 업로드 시 결합 | `engine/runtime/src/runtime_renderer.cpp:257`, `:403` |
| 선택 | 거리 + 10% 히스테리시스. 거리 0이면 자동(반지름의 10배 / 25배, FOV 보정) | `engine/runtime/src/runtime_lod.hpp:11-17`, `engine/runtime/src/runtime_frame.cpp:417-441` |
| G-Buffer/CSM 일치 | 두 패스가 같은 드로우 목록을 사용 | `engine/runtime/src/runtime_frame.cpp:417` |
| 씬 속성 | `MeshRenderer.lod_enabled`(기본 true), `lod1_distance`, `lod2_distance` | `engine/ecs/include/yunreal/ecs/components.hpp:38` |
| 통계 보정 | 삼각형 카운터가 인스턴스 수를 곱하지 않던 기존 오류 수정 | `engine/rhi/src/rhi_command_list_vk.cpp:704`, `:749` |

RT-GI의 BLAS, meshlet AOV, 물리는 LOD0을 그대로 씁니다. 스키마·TypeScript 정의·에디터 인스펙터("Distance LOD")를 함께 갱신했고, 속성이 없는 기존 씬 JSON은 기본값으로 읽힙니다.

### 2.2 측정

조건: 50,880 삼각형 바위 400개 + 지면, Release, 1920x1080 헤드리스, 검증 레이어 끔. `profile_frame(120)` 7회의 중앙값을 OFF/ON 번갈아 두 번 측정했습니다.

| 지표 | OFF (1차 / 2차) | ON (1차 / 2차) | 변화 |
| --- | --- | --- | --- |
| G-Buffer GPU (ms) | 4.07 / 4.10 | 1.28 / 1.29 | −68.6% |
| 그림자 GPU, CSM 4장 (ms) | 10.42 / 10.59 | 3.15 / 3.15 | −70.0% |
| GPU 전체 (ms) | 16.59 / 16.71 | 6.45 / 6.53 | −61% |
| 프레임 p50 (ms) | 16.96 / 17.10 | 6.94 / 6.97 | −59% |
| 프레임 p95 (ms) | 18.81 / 17.73 | 7.54 / 7.55 | |
| G-Buffer 삼각형 | 20,352,012 | 5,484,794 | −73.1% |
| 그림자 삼각형 | 81,408,048 | 21,939,176 | −73.1% |
| LOD0/1/2 인스턴스 | 401 / 0 / 0 | 5 / 82 / 314 | |

- 이 장면에서 OFF는 60 FPS(16.67 ms)를 넘고, ON은 약 144 FPS입니다.
- 검증 레이어를 켠 실행: 에러 0건 (G-Buffer/그림자/전체 GPU ms — OFF 4.10/10.50/16.58, ON 1.29/3.15/6.48).
- 화질(ON 대 OFF, lit): SSIM 0.99963, PSNR 59.89 dB, FLIP 평균 0.0023 / 최대 0.156.

## 3. BC5/BC7 텍스처

### 3.1 지원 범위와 위치

| 항목 | 내용 | 위치 |
| --- | --- | --- |
| RHI 형식 | `BC5_UNORM`, `BC7_UNORM`, `BC7_SRGB` | `engine/rhi/include/yunreal/rhi/rhi_types.hpp:36-38`, `engine/rhi/src/rhi_format_utils.hpp:86-106` |
| 컨테이너 | DDS DX10 헤더, 2D 단일 텍스처, 밉 체인, 페이로드 크기 정확 일치 검사, 전체 밉 합계 256 MiB 이하(MCP 에셋 상한과 동일) | `engine/asset/src/dds.cpp:41` |
| 인코더 | BC5(stb_dxt, 밉마다 노멀 재정규화), BC7 mode 6(자체 구현) | `engine/asset/src/bc_encode.cpp:153` |
| 런타임 업로드 | CPU 디코딩 없이 블록을 직접 업로드. sRGB 여부는 슬롯이 결정, sRGB 슬롯의 BC5는 거부 | `engine/runtime/src/runtime_renderer.cpp:165`, `:493` |
| 노멀 복원 | 바인딩한 텍스처의 형식이 `BC5_UNORM`이면 GPU 상수에 표식을 넣어 Z 재구성 (gbuffer, foliage_gbuffer, decal, transparent_forward). 텍셀 값으로는 판별하지 않음. detail 노멀(gbuffer, water)은 XY만 읽어 표식이 필요 없음 | `engine/render/pbr/src/pbr_internal.hpp:30`, `shaders/common/normal_map.slang:6` |
| MCP 검증 | `.dds` 허용 목록, 헤더/크기 검사, 색 채널이 필요한 슬롯의 BC5 거부 | `engine/ai_bridge/src/mcp_asset_validation.cpp:119`, `engine/ai_bridge/src/mcp_asset_material.cpp:134` |
| 메모리 측정 | 드라이버가 요구하는 텍스처 메모리 조회 | `engine/rhi/src/rhi_device_vk.hpp:179` |

변환 CLI:

```text
yunreal_cli texture compress <image> --out <file.dds> --format bc7|bc7-srgb|bc5 [--no-mips]
```

### 3.2 VRAM

2048x2048 텍스처 5장(전체 밉): albedo·emissive는 BC7 sRGB, normal은 BC5, metallic-roughness·occlusion은 BC7. DDS 파일은 각 5,592,580 바이트입니다.

| 구성 | 바이트 | MiB |
| --- | --- | --- |
| RGBA8 | 111,856,640 | 106.67 |
| BC5/BC7 | 27,973,120 | 26.68 |
| 배율 | **3.999배** | |

**"4배 이상" 기준에는 미달합니다.** BC5/BC7은 8 bpp, RGBA8은 32 bpp여서 4배가 상한입니다. 2x2·1x1 밉도 블록 하나(16 바이트)를 온전히 쓰고 할당 정렬이 더해지므로 전체 밉 체인에서는 4배에 닿지 않습니다. 256x256 테스트에서는 702,464 대 179,200 바이트(3.92배)였습니다. 4배를 넘기려면 일부 맵에 4 bpp 형식(BC1/BC4)을 써야 합니다.

### 3.3 렌더 검증

| 비교 (PNG 대 DDS) | SSIM | PSNR (dB) |
| --- | --- | --- |
| albedo AOV | 0.99992 | 60.77 |
| lit | 0.99986 | 61.82 |

입력이 합성 체커·그라디언트 이미지이므로 실제 사진 텍스처보다 낙관적인 수치입니다.

노멀 AOV 중심 픽셀(세 값의 각도 차이 0.8° 미만):

| 입력 | 값 |
| --- | --- |
| PNG | (0.567383, -0.215210, 0.794434) |
| BC5 | (0.568359, -0.215576, 0.793457) |
| BC7 | (0.563965, -0.213867, 0.797363) |

검증 에러는 0건입니다.

파랑 채널이 0에 가까워도 형식에 따라 디코딩되는지 확인한 노멀 AOV 중심 픽셀:

| 입력 | 값 |
| --- | --- |
| RGB PNG, 접선 노멀 (0.99, 0.0, 0.02) | (0.999512, 0.003948, 0.019745) |
| RGB PNG, 텍셀 (230, 128, 0) | (0.626465, 0.003056, -0.779297). 수정 전에는 BC5로 오판해 (0.803711, 0.003922, 0.594238) |
| BC5, 원본 텍셀 (230, 128, 203) | (0.803711, 0.003922, 0.594238), Z 복원 |

## 4. MCP 재질 경고

### 4.1 형식

`{code, message, material, slot, path, entities}` (`engine/ai_bridge/include/yunreal/ai_bridge/mcp_server.hpp:27`)

코드: `material_not_found`, `material_parse_error`, `unknown_texture_slot`, `invalid_texture_ref`, `texture_not_found`, `texture_invalid`, `texture_format_mismatch`, `texture_load_failed`, `mesh_load_failed`.

### 4.2 노출 대상

| 도구 | `warnings` 필드 | 위치 |
| --- | --- | --- |
| `scene.inspect` | 경고가 있을 때만 | `engine/ai_bridge/src/mcp_default_tools.cpp:261` |
| `scene.patch` (live) | 경고가 있을 때만 | `engine/ai_bridge/src/mcp_default_tools.cpp:293` |
| `material.write` | 항상 배열 | `engine/ai_bridge/src/mcp_asset_material.cpp:192` |
| `asset.apply` | 항상 배열 | `engine/ai_bridge/src/mcp_asset_material.cpp:238` |
| `scene.load` | 항상 배열 | `engine/runtime/src/runtime_mcp_bridge.cpp:105` |

수집은 `engine/runtime/src/runtime_warnings.cpp:23`(경고 최대 64개, 경고당 엔티티 16개), 재질별 진단은 `engine/runtime/src/runtime_material.cpp:110`, `:332`입니다. 기존 응답 필드는 바꾸지 않았고, `scene.inspect` 결과를 다시 씬으로 읽어도 `warnings` 때문에 실패하지 않습니다.

## 5. 빌드와 테스트

| 항목 | 결과 |
| --- | --- |
| Debug 전체 테스트 | 587 통과 / 0 실패 (2,577.18초) |
| 프로젝트 코드 `/W4 /WX` 경고 | 0건 (서드파티 `_deps`의 경고는 제외) |
| Release 빌드 | 성공 |
| Vulkan 검증 에러(VUID) | 0건 |

신규 테스트 15개:

- `tests/unit/asset/test_asset_lod_dds.cpp` (5): LOD 축소 비율, BC7 인코더, DDS 왕복·손상 파일 거부, mip 크기 계산의 시프트·오버플로 차단, 비정상 mip 수·치수·상한 초과 헤더 거부
- `tests/unit/runtime/test_runtime_lod.cpp` (3): 히스테리시스, 기존 씬 기본값, G-Buffer/CSM 일치(그림자 삼각형 = G-Buffer의 4배)
- `tests/unit/runtime/test_runtime_bc_textures.cpp` (2): PNG 대 BC 렌더 일치와 메모리, MCP DDS·경고
- `tests/unit/runtime/test_runtime_normal_formats.cpp` (4): 파랑 0 RGB 노멀의 3채널 디코딩, BC5 Z 복원, detail 노멀 RGB/BC5 일치, 데칼·투명 패스의 BC5 표식
- `tests/unit/runtime/test_runtime_foliage.cpp` (1): 식생 패스의 BC5 표식

전체 실행에서 관찰한 불안정 테스트:

- `ECR-G09 streaming 11`: 첫 실행에서 4.15 ms > 3 ms로 실패, 재실행과 최종 실행은 통과. 시간에 민감한 테스트이며 실험 B에서도 같은 현상이 있었습니다.
- `Runtime shore foam mask`: 첫 실행에서 실패, 코드 수정 없이 재실행과 최종 실행은 통과. **원인은 확인하지 못했습니다.**

기준 커밋 `fd307a8`만으로 실행한 깨끗한 테스트 결과는 없습니다. 처음 시도한 기준 빌드는 도중에 헤더를 수정해 객체 파일이 섞였으므로 폐기했습니다.

## 6. 60 FPS 예산 (기존 샘플)

`samples/03_vertical_slice/scenes/arena.yun.scene.json`, 200 프레임 3회:

| 검증 레이어 | GPU (ms) | p50 (ms) | p95 (ms) | 에러 |
| --- | --- | --- | --- | --- |
| 끔 | 2.19 | 2.66 | 2.92 | |
| 켬 | 1.97 | 4.54 | 6.40 | 0건 |

LOD 인스턴스는 13 / 0 / 0으로 기존 장면의 화면에는 변화가 없습니다.

## 7. 미달 항목과 잔여 리스크

### 7.1 미달 / 킬 후보

1. VRAM 절감 3.999배 (기준 4배 이상).
2. KTX2 미지원. DDS 하나만 지원합니다. 레거시 DXT 헤더, 텍스처 배열, 큐브맵도 받지 않습니다.

### 7.2 잔여 리스크

- LOD 전환은 즉시 교체이며 크로스페이드가 없어 팝핑이 보일 수 있습니다.
- RT-GI BLAS와 meshlet AOV는 LOD0을 사용합니다.
- 미리 로드하지 않은 모델은 첫 사용 때 LOD 생성이 렌더 스레드에서 동기 실행됩니다(비용 미측정).
- 정점이 심하게 분리된(flat shading) 메시나 다중 재질 메시는 덜 줄어들 수 있습니다.
- LOD가 기본 켜짐이라 큰 메시를 쓰는 기존 씬의 화면이 달라질 수 있습니다.
- 새로 저장한 씬에는 `lod_*` 키가 들어가며 이전 빌드는 읽지 못합니다.
- terrain 레이어, HLOD 베이커, glTF 임포트 의존 파일 허용 목록은 DDS를 받지 않습니다.
- BC7 인코더는 mode 6만 사용하므로 색이 복잡한 블록의 화질이 전용 인코더보다 낮을 수 있습니다.
- 16384x16384 전체 밉 체인 DDS(약 341 MiB)는 256 MiB 상한으로 거부됩니다. 변환 CLI는 이런 파일도 만들 수 있습니다.
- `textureCompressionBC`가 없는 장치에서는 DDS를 CPU로 풀어 주는 대체 경로가 없습니다.
- 헤더는 정상이지만 데이터가 손상된 이미지는 프레임을 렌더한 뒤에야 경고에 나타납니다.
- 공개 계약 헤더(`rhi_types`, `rhi_device`, `components`, `scene_codec`, `mcp_server`, `frame_report`, `engine_runtime`)를 수정했으므로 병합 전 확인이 필요합니다.

## 8. 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```

LOD·텍스처 측정은 Release 빌드 후 저장소 루트에서 `docs/experiments/exp_c_lod_bc_compression/measure.py`를 실행합니다(표준 라이브러리만 사용).
