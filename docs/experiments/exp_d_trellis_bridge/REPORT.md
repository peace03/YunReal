# 실험 D 마일스톤 3 — TRELLIS.2 오프라인 변환·임포트 브리지

- 브랜치: `peace03/exp-d-m3-trellis-bridge` (기준 커밋 `3350351`)
- 측정일: 2026-12-09
- 환경: Windows 11, RTX 3070 Laptop (8 GB), Vulkan SDK 1.4.363.1
- 범위: **TRELLIS.2는 실행하지 않았습니다**(Linux + 24 GB 이상 VRAM 필요). 원격 GPU·외부 API·계정·결제 호출은 0건이며, 입력은 모두 합성 데이터, 원격 응답은 `127.0.0.1` 모의 서버입니다.
- 라이선스 표: [LICENSES.md](LICENSES.md), 워커 계약: [`tools/trellis_bridge/CONTRACT.md`](../../../tools/trellis_bridge/CONTRACT.md)

## 1. 요약

| 목표 | 결과 | 판정 |
| --- | --- | --- |
| 단일 파이프라인 변환 | GLB → 감면 GLB + BC5/BC7 DDS + `.yun.mat.json` + 프리팹 | 달성 |
| 예산 감면 | 1,046,528 → 50,000 / 15,000 삼각형, 예산 충족 4/4 | 달성 |
| 텍스처 메모리 | 2048px 3장 DDS 16,777,296 바이트(RGBA8 67,108,860) — **4.0배** | 달성 |
| 렌더 E2E | 삼각형 119,400 → 15,000, 재질 텍스처 GPU 4,199,424 → 1,055,232 바이트(3.98배), 검증 에러 0건 | 달성 |
| 감면 후 watertight | 입력은 watertight, 출력에 비다양체 에지 1~18개 | **미달** |
| 실제 TRELLIS.2 산출물 검증 | 실행하지 않음 | **미검증** |
| 라이선스 | 본체 MIT, 파이프라인에 비상업 구성 요소 존재 | [LICENSES.md](LICENSES.md) |

## 2. 구성

```text
[원격 워커] --HTTP/JSON (명시한 URL만)--> trellis_client.py --GLB/PNG-->
  yunreal_cli trellis import  |  MCP asset.convert_generated
    └ yr::asset::convert_generated_asset (L2, 네트워크 없음)
        검사 → 병합 → 법선/접선 → 감면 → BC5/BC7 → 재질·GLB·프리팹·보고서
  → MCP asset.apply(mesh, material) → 런타임 렌더
```

| 단계 | 내용 | 위치 |
| --- | --- | --- |
| 진입점 | `convert_generated_asset` | `engine/asset/src/generated_asset.cpp:157` |
| 입력 검사 | `.glb` 자체 완결, 256 MiB, 4,000,000 삼각형, WebP·외부 버퍼·폴더 밖 URI 거부 | `engine/asset/src/generated_asset_input.cpp:197` |
| 병합 | 노드 변환 적용, 거울 변환은 감기 반전, 재질 1개만 허용 | `engine/asset/src/generated_asset_mesh.cpp:29` |
| 법선·접선 | 없거나 비정상이면 면적 가중 법선, `meshopt_generateTangents`(glTF 방향) | `engine/asset/src/generated_asset_mesh.cpp:115` |
| 감면 | `meshopt_simplifyWithAttributes`(법선·UV 가중). 예산 미달 시에만 `meshopt_SimplifyPermissive`로 UV 심 허용 후 경고 | `engine/asset/src/generated_asset_mesh.cpp:141` |
| 통계 | 위치 용접 후 경계·비다양체 에지, 퇴화 삼각형, watertight | `engine/asset/src/generated_asset_mesh.cpp:176` |
| 텍스처 | albedo·emissive → `BC7_SRGB`, normal → `BC5_UNORM`, metallic-roughness·occlusion → `BC7_UNORM`, 전체 밉, PNG/JPEG만 | `engine/asset/src/generated_asset.cpp:45`, `:84` |
| 프리팹 | 기존 `import_gltf_asset` 재사용(스케일·바닥 피벗·박스 콜라이더), `MeshRenderer.material` 연결 | `engine/asset/src/generated_asset.cpp:123` |
| 출력 안전 | 링크 거부, 기본 덮어쓰기 금지, 원본 GLB 보호, 원자적 쓰기, 실패 시 생성 파일 삭제 | `engine/asset/src/generated_asset_output.hpp:29` |
| GLB 쓰기 | 레시피 내보내기와 공용화, **텍스처를 넣지 않음**(런타임이 RGBA8로 중복 업로드하지 않게) | `engine/asset/src/mesh_glb_writer.cpp:103` |
| CLI | `yunreal_cli trellis import` | `apps/yunreal_cli/src/cmd_trellis.cpp:36` |
| MCP | `asset.convert_generated`(경로 가둠, 씬 폴더 기준 결과) | `engine/ai_bridge/src/mcp_asset_tools.cpp:46`, `engine/ai_bridge/src/mcp_asset_generated.cpp:22` |
| 어댑터 | `unpack`(오프라인), `generate`(URL 명시 시에만), https 강제, 리다이렉트 거부, sha256 검증 | `tools/trellis_bridge/trellis_client.py:53`, `:95` |

### 2.1 런타임 변경

런타임은 재질의 텍스처 경로를 씬 폴더 기준으로만 해석했습니다. GPU E2E에서 에셋 폴더에 만든 재질의 텍스처가 로드되지 않는 것을 확인해, 기존 해석이 모두 실패할 때만 재질 파일 폴더에서 찾는 폴백을 넣었습니다(`engine/runtime/src/runtime_material.cpp:172`). 기존에 해석되던 경로의 동작은 바뀌지 않습니다.

### 2.2 공개 헤더 변경 (병합 전 확인 필요)

- 신규 `engine/asset/include/yunreal/asset/generated_asset.hpp`
- `MaterialAsset::occlusion_texture` 추가, 로더가 glTF `occlusionTexture`를 읽음(`mesh_loader.hpp`)
- `AssetImportOptions::material_path` 추가(`asset_importer.hpp`)

## 3. 실측

### 3.1 CLI (Release)

`measure.py`: 굴곡 있는 구, 법선·접선 없음, 2048px PNG 3장. "차트"는 8x8 쿼드마다 UV 섬을 나눈 8,192개 차트로 생성 모델의 잘게 나뉜 아틀라스를 흉내 낸 것입니다. 시간은 PNG 디코딩·BC 인코딩을 포함한 프로세스 전체입니다.

| 입력 | 예산 | 삼각형 전 → 후 | 정점 후 | 감면 오차 | 비다양체 에지 | UV 심 붕괴 | GLB 바이트 전 → 후 | 시간(초) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 단일 아틀라스 | 50,000 | 1,046,528 → 50,000 | 27,511 | 0.00031 | 12 | 아니요 | 27,943,812 → 1,921,804 | 9.7 |
| 단일 아틀라스 | 15,000 | 1,046,528 → 15,000 | 9,580 | 0.00083 | 1 | 아니요 | 27,943,812 → 641,104 | 9.3 |
| 8,192 차트 | 50,000 | 1,046,528 → 49,996 | 60,177 | 0.00037 | 18 | 아니요 | 30,698,352 → 3,489,720 | 9.4 |
| 8,192 차트 | 15,000 | 1,046,528 → 15,000 | 21,134 | 0.00061 | 5 | **예** | 30,698,352 → 1,195,708 | 14.9 |

- 원본 GLB 바이트에는 내장 PNG가 포함되고 출력에는 없습니다.
- 감면 오차는 meshoptimizer가 보고한 메시 크기 대비 값입니다.

### 3.2 GPU E2E (Debug, 검증 레이어 켬, 192x192)

`tests/unit/runtime/test_runtime_generated_asset.cpp`: 512px 텍스처를 내장한 119,400 삼각형 구를 그대로 렌더한 것과, MCP `asset.convert_generated` → `asset.apply`로 변환해 렌더한 것을 비교합니다.

| 지표 | 원본 | 변환 |
| --- | --- | --- |
| G-Buffer 삼각형 | 119,400 | 15,000 |
| 재질 텍스처 GPU 바이트 | 4,199,424 | 1,055,232 |
| albedo AOV 평균 절대 차이 | — | 0.10 / 255 |
| 중심 법선과 해석적 기대값의 내적 | — | 0.999972 (약 0.4°) |
| Vulkan 검증 에러 | 0 | 0 |
| `asset.apply` 경고 | 0 | 0 |

법선은 원본 렌더가 아니라 기대값과 비교했습니다. 원본 GLB에는 `TANGENT`가 없어 로더가 UV와 무관한 접선을 만들기 때문에, 같은 법선맵이 다른 방향으로 기울어집니다(내적 0.948). 브리지는 UV 기준 접선을 생성합니다.

VRAM 절감이 4배에 약간 못 미치는 이유는 실험 C와 같습니다(작은 밉의 블록 단위와 할당 정렬).

## 4. 빌드와 테스트

| 항목 | 결과 |
| --- | --- |
| Debug 전체 테스트 | 614개 중 613 통과, 1 실패 후 단독 재실행 통과 |
| 실패한 테스트 | `QuickJS script engine warm hot-reload applies changes in under 30ms` — 시간 제한 테스트. 재실행에서 27.2 / 20.3 / 6.6 ms |
| 프로젝트 코드 MSVC 경고 (Debug, Release) | 0건 (서드파티 `_deps`·CPM 캐시 경고 제외) |
| Release 빌드 | 성공 |
| 전체 테스트 로그의 `VUID` | 0건 |

신규 테스트 8개:

- `tests/unit/asset/test_generated_asset.cpp` (5): 감면·DDS 형식·재질·프리팹, 법선/접선 생성과 방향, 동반 텍스처 5슬롯, 악성 입력 거부와 잔여 파일 0, 덮어쓰기·원본·junction 보호
- `tests/unit/ai_bridge/test_generated_asset_tool.cpp` (1): 씬 상대 결과와 경로 탈출 차단
- `tests/unit/runtime/test_runtime_generated_asset.cpp` (1): GPU E2E
- CTest `trellis_bridge_client_mock_e2e` (1, 내부 5개): 네트워크 0건, URL·응답 거부, 부분 쓰기 정리, 모의 워커 → 실제 CLI 변환

## 5. 한계와 잔여 리스크

- **실제 TRELLIS.2 산출물로는 검증하지 않았습니다.** 합성 구는 자기 교차·얇은 껍질·작은 구멍·투명 재질이 없습니다. 실제 샘플 GLB를 받으면 감면 품질과 심(seam)을 다시 확인해야 합니다.
- 감면은 위상을 보존하지 않습니다. 비다양체 에지가 생길 수 있고 구멍 메우기·리메시는 하지 않습니다. 보고서의 `watertight`와 경고를 확인하십시오.
- UV 심을 붕괴시킨 경우 텍스처 번짐이 보일 수 있습니다. 화질 지표(SSIM)는 이 경우에 대해 측정하지 않았습니다. 심하면 예산을 올리거나 워커에서 감면·재베이크하십시오.
- 고폴리 → 저폴리 법선맵 베이크는 없습니다. TRELLIS.2의 공개 GLB 내보내기는 base color·metallic·roughness·opacity를 다루므로 normal·occlusion·emissive 슬롯은 비어 있을 수 있습니다.
- 재질 1개만 지원합니다. `COLOR_0`, `normalTexture.scale`, `occlusionTexture.strength`, 두 번째 UV 세트는 반영하지 않고 경고합니다.
- BC7 인코더는 mode 6 전용이라 최종 아트 품질에는 외부 인코더가 나을 수 있습니다.
- 프리팹의 `mesh`·`material`은 기존 임포터 관례대로 프리팹 폴더 기준입니다. `import_report.json`은 같은 폴더에 변환하면 덮어씁니다.
- `overwrite`를 켠 변환이 중간에 실패하면 이미 교체한 파일은 새 버전으로 남습니다(파일 단위 원자성).
- 재질 폴더 폴백은 씬 폴더·상위 폴더·저장소에 같은 이름의 파일이 있으면 그쪽이 우선합니다.
- 원격 계약은 동기 요청 하나입니다. 긴 생성 작업용 작업 ID·폴링·재시도는 없습니다. 워커(서버) 구현도 없습니다.
- Windows에서 CLI 인자의 ANSI 코드 페이지에 없는 문자는 경로에 쓸 수 없습니다(기존 CLI와 동일).

## 6. 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
python docs/experiments/exp_d_trellis_bridge/measure.py build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe
```
