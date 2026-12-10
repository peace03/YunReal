# 실험 보고서: FormFrame 기법 로드맵 P1 — 메시 품질 지표 · `mesh.shape_diff` · QA 조건부 배치 DAG

## 1. 범위와 클린룸 원칙
- 목표: AI 에이전트가 만든 메시를 렌더 없이 정량 검수하고(품질 지표·레퍼런스 형상 비교), 여러 MCP 호출을 QA 결과에 따라 조건부로 묶어 실행하는 기능 3건.
- 클린룸: 외부 AGPL-3.0 저장소의 소스·스키마·파일은 열람·복사·이식·링크하지 않았습니다. 이면각·삼각형 종횡비·UV 래스터(top-left 채움 규칙)·면적 가중 변동계수, 직교 투영 래스터화·다수결 축소·정확한 유클리드 거리 변환(포물선 하한 포락선)·IoU, 칸(Kahn) 위상 정렬 같은 표준 알고리즘만으로 YunReal 타입(`PartMesh`, `MeshAsset`, `qa_gate`)에 맞춰 새로 설계했습니다. 외부 라이브러리 추가는 없습니다.
- 레이어: 계산은 `yr_asset`(L2: `mesh_quality.hpp`, `mesh_shape_diff.hpp`, `image_io`의 메모리 PNG 인코더), MCP 도구는 `yr_ai_bridge`(L4). 상위 레이어 의존은 없습니다. 기존 응답은 하위호환입니다(새 인자는 모두 선택, `quality`를 주지 않은 `mesh.lint` 응답은 이전과 동일 — 시험으로 확인).

## 2. 변경 요약
| 영역 | 파일 |
|---|---|
| 품질 지표 | `engine/asset/include/yunreal/asset/mesh_quality.hpp`, `engine/asset/src/mesh_quality.cpp`(위상: 칼날·핀치·슬리버), `mesh_quality_uv.cpp`(UV 겹침·텍셀 밀도·판정·옵션) |
| 형상 비교 | `engine/asset/include/yunreal/asset/mesh_shape_diff.hpp`, `engine/asset/src/mesh_shape_{raster,diff}.cpp`, `mesh_shape_internal.hpp`, `image_io`의 `encode_png_rgba8` |
| MCP | `engine/ai_bridge/src/mcp_mesh_internal.hpp`(공유 도우미), `mcp_mesh_quality.cpp`(게이트·면제 패치), `mcp_shape_diff_tool.cpp`, `mcp_batch_tool.cpp`, `mcp_mesh_tools.cpp`(`quality` 통합), `mcp_meta_tools.cpp`(`batch` 도메인), `mcp_default_tools.cpp` |
| 시험 | `tests/unit/asset/test_mesh_quality.cpp`(8), `test_mesh_shape_diff.cpp`(4), `tests/unit/ai_bridge/test_qa_dag_tools.cpp`(6) — 신규 18 케이스 |
| 문서 | `docs/architecture/05-ai-bridge-and-mcp.md` §8, 이 보고서 |

## 3. 항목별 실측과 판정

### 3.1 `mesh.lint` 품질 지표 확장 — **성공**
지표 정의와 기본 한도: `razor_edge_ratio`(볼록 에지 중 법선 꺾임 > 100°인 에지의 길이 비율, ≤ 0.02), `shading_pinch_count`(12° 미만 모서리 6개 이상이 곡면에 모인 정점, ≤ 0), `sliver_ratio`(최장 변²/(2·면적) > 100인 삼각형 비율, ≤ 0.05), `uv_overlap_ratio`(UV 래스터에서 2회 이상 덮인 셀 비율, ≤ 0.01), `texel_density_cv`(√(UV 면적/표면 면적)의 면적 가중 CV, ≤ 0.35). `output_mode:"gate"`에서는 이 이름이 그대로 `metric`이 되고, `suggested_patches`는 `add /quality/max_*`(측정값으로 한도를 올리는 면제)입니다.

| 주입 결함 / 정상 메시 | 결과 |
|---|---|
| 정상: 아틀라스 UV 큐브 | 결함 0, razor 0, pinch 0, sliver 0, UV 겹침 0, 텍셀 CV < 0.001 |
| 정상: 레시피 원기둥(r 0.1, h 1)·구·판 | 결함 0 (박스 투영 UV, 겹침 검사 끔) |
| 정상: 레시피 테이블(MCP, `quality:{}`) | `ok:true`, razor 0 |
| 칼날: 꼭지각 10° 삼각 프리즘 | razor 에지 1개, 길이 비율 0.05~0.15 구간(약 0.089) → `razor_edge` 탐지. 꺾임 한도를 90°로 낮추면 85° 밑변 2개도 포함해 3개 |
| 핀치: 48분할 원뿔 꼭짓점 | `shading_pinch_count == 1`(평면 밑면 팬 중심은 제외), 8분할은 0 |
| 슬리버: 큐브 + 1 m × 1 mm 바늘 4개 | `sliver_ratio == 4/16`, 결함은 `sliver` 1건뿐 |
| UV 겹침: 6면을 같은 UV 사각형에 겹침 | `uv_overlap_ratio > 0.95` → `uv_overlap` 탐지(`check_uv_overlap:false`면 통과) |
| 텍셀 불균일: 한 면만 UV 4배 | `texel_density_cv ≈ 0.745` → `texel_density` 탐지, 겹침 결함 없음 |
| MCP 원뿔 지붕(31° 테두리, 32분할) | 게이트 실패: `razor_edge_ratio`, `shading_pinch_count`; 제안 패치를 `/quality`에 적용 후 재검사 `passed:true` |
| MCP `.glb`(레시피에서 내보낸 테이블) | 박스 투영 UV가 타일링되어 `uv_overlap_ratio > 0.3`로 탐지(`.glb` 기본은 겹침 검사 켬), `check_uv_overlap:false`면 통과·텍셀 CV < 0.05 |

참고(판정 외 관찰) — 실험 D 소품 레시피를 기본 한도로 잰 값(Release):

| 레시피 | 삼각형 | razor | pinch | sliver | 텍셀 CV | 시간 |
|---|---|---|---|---|---|---|
| `jeju_jeongnang_wall` | 6,958 | 0.0007 | 63 | 0.0548 | 0.040 | 107 ms |
| `table_bench` | 308 | 0 | 2 | 0.0390 | 0.020 | 18 ms |
| `lighthouse_lantern` | 3,580 | 0.0036 | 0 | 0.0101 | 0.044 | 97 ms |

정낭 돌담(구 ∩ 상자로 만든 돌 54개)은 불리언 절단선에서 생긴 좁은 삼각형 팬 때문에 핀치 63·슬리버 5.5%로 기본 한도를 넘습니다. 실제 CSG 산출물의 특성이라 결함으로 보고하는 것이 맞다고 판단했지만, 정상 소품으로 볼지는 사람 검수가 필요합니다(잔여 위험 참조).

### 3.2 `mesh.shape_diff` — **성공**
시험 형상: 계단형 탑(밑 1.0×0.4, 가운데 0.6×0.8, 위 0.3×0.4 m), 레퍼런스는 같은 메시를 480×640(여백 40px)으로 자체 투영한 PNG(알파/흰 배경 두 방식). 작업 해상도 256, 슬라이스 8.

| 기준 | 실측 | 판정 |
|---|---|---|
| (a) 자체 투영 레퍼런스 | `silhouette_iou` **1.000**, `aspect_ratio_err_pct` **1.5e-6 %**, `contour_chamfer_px` 0, 8개 슬라이스 모두 ok, 정렬 `fit_height` (알파·`corner_color` 동일). side·top 뷰도 IoU ≥ 0.95 | 통과 (≥ 0.95, ≤ 2 %) |
| (b-1) X축 1.5배 왜곡 | IoU **0.668**, 종횡비 오차 50 %, 8개 슬라이스 모두 `too_wide`(+50 % ± 5), 슬라이스별 `scale_x_hint` ≈ 0.667, `global_scale_x_hint` **0.669**, 중심 오프셋 < 1 cm | 통과 |
| (b-2) 상단 블록 절단 | IoU **0.880**, 정렬 `fit_width_bottom`(남은 부분 기준), 위쪽 슬라이스 0–1만 누락(`missing`/메시 폭 < 10 %), 나머지 6개 ok | 통과 |
| (c) 단일 뷰 진단 시간 | Release **27.6 ms**(5회 중 최소), 첫 호출 40–54 ms. Debug(최적화 없음)는 125–140 ms, 한 번의 측정에서는 최소값이 0.9 s로 튀었음(원인 미확인, 기준 대상 아님) | 통과 (< 100 ms, Release) |

MCP 경로: 자체 투영 테이블 `passed:true`(IoU ≥ 0.95), 1.5배 테이블은 게이트 실패(`silhouette_iou`, `aspect_ratio_err_pct`) + 4색 오버레이 PNG 저장. 경로 보안: `.png`만, 루트 밖·정션 경유 거부, 오버레이가 레퍼런스 자체를 덮어쓰면 거부, 기존 오버레이는 `overwrite` 없이 `AlreadyExists`. 게이트 응답 ≤ 1,800 B.

한계: 스케일 정보가 없는 단일 실루엣이라 "가로로 1.5배"와 "다리가 짧음"처럼 같은 IoU로 설명되는 형상이 있습니다(얇은 다리의 테이블이 그 예: 너비 맞춤 정렬이 IoU 0.667로 높이 맞춤보다 좋아 "상단 누락"으로 읽힘). 그래서 MCP 시험은 판정만, 슬라이스 힌트 정확도는 특징이 뚜렷한 탑 형상으로 증명했습니다. 정렬은 높이 맞춤을 기본으로 하고 너비 맞춤은 IoU를 0.02 넘게 올릴 때만 채택합니다.

### 3.3 `batch.run` QA 조건부 DAG — **성공**
`06-orchestration-dag.md`(워커 DAG)의 원칙 — 계획을 먼저 확정하고, 단계 실패를 격리하고, 게이트 통과 후에만 다음 단계 — 을 도구 호출 수준에 적용했습니다.

- (a) `mesh.generate → mesh.lint(glb_path:"@gen.path", gate) → mesh.shape_diff(only_if_pass:"lint")`:
  - 정상 테이블: 3 스텝 모두 `ok`, 배치 `status:"ok"`, `passed:true`, `@gen.path`가 `"props/good.glb"`로 치환됨.
  - 떠 있는 꽃병(의도적 결함): gen `ok`(내보냄, `passed:false`), lint `ok`·`passed:false`, shape **`skipped`**(`reason: "only_if_pass: lint did not pass"`), `skipped_count 1`. 게이트 응답(≤ 1,800 B): 실패 3건(gen·lint `not_passed`, shape `skipped`).
  - 도구 오류 스텝은 `failed`, 그 출력을 읽는 스텝은 `skipped`, 독립 스텝은 계속 실행(`status:"failed"`).
- (b) 거부(`dry_run:true`와 실제 실행 **모두** 오류 반환): 순환(`only_if_pass` 상호 참조, `@` 상호 참조, 자기 참조), `batch.run` 중첩, 스텝 33개(상한 32), 빈 스텝, 미존재 `@step`, 미존재 `only_if_pass`, 중복 id, 미존재 도구, 잘못된 id(`a.b`).
- 기타: `dry_run`은 아무것도 실행하지 않고 의존성 순서(`order`)만 반환(파일 미생성 확인). `"@idx.domains.0.domain"`처럼 배열 인덱스 경로와 타입 유지 치환, `"@@"` 리터럴 이스케이프.
- 노출: `tools.index`에 `batch` 도메인, `tools.domain`/`describe`/`template`로 `batch.run`·`mesh.shape_diff` 조회 확인(전 도구 도달 시험도 통과).

## 4. 빌드·시험
- Debug 전체 빌드 `/W4 /WX`: 1st-party 경고 0, 오류 0(경고는 `_deps`·CPM 캐시의 서드파티 소스뿐).
- Release 빌드(`windows-msvc-release`): 1,721 단계 전부 성공, 1st-party 경고 0. Release에서 신규 시험(`[mesh_quality]`, `[shape_diff]`, `[batch]`) 전부 통과.
- Debug ctest: 650개 중 647–648개 통과, 실패는 모두 기존·환경성(§4.1).
- Vulkan 검증 오류: §4.1의 GPU 시험(`validation_error_count() == 0` 단언)으로 확인.

### 4.1 Debug ctest 결과
- 전체 **650개**(기존 632 + 신규 18)를 30분/2시간 실행 제한 때문에 세 구간(1–325, 326–554, 555–650)으로 나눠 실행했습니다. 신규 18개는 전부 통과했습니다.
- 첫 실행 실패 6개 → 개별 재실행:
  - 재실행에서 통과(일시적 실패): #39 RHI UBO 범위(첫 실행 0xc0000409), #406 QuickJS 핫리로드 30 ms, #479 Phase 4 E2E 플레이어.
  - **계속 실패 3개 — 모두 이번 변경과 무관한 모듈**:
    - #31 `RHI texture initialState, odd buffer upload, command validation, and multi-frame GC`: RHI 내부 `pop_back() called on empty vector` 어설션으로 중단. **변경 전 빌드(main 체크아웃, 12/7 빌드)에서도 똑같이 중단**되어 기존 문제(드라이버·환경 의존 추정)로 판단했습니다.
    - #493 지형 G-Buffer 1080p 예산(< 2.0 ms): 실측 2.4–3.5 ms, #571 스트리밍 셀 로드 커밋(< 3 ms): 실측 3.6–5.6 ms. 실행마다 값이 크게 흔들리는 GPU/CPU 시간 예산 시험이며, 측정 시 같은 PC에서 다른 워커 워크트리 작업이 동시에 돌고 있었습니다. 이 시험들이 쓰는 렌더·스트리밍·메시 로더 코드는 이번에 수정하지 않았습니다.
- 병합 전 재검증(같은 HEAD, 650개를 1–250·251–450·451–650 세 구간으로 실행): **648개 통과**, 이번에는 #31도 통과. 남은 실패는 #493·#571 두 개입니다. 단독 3회 재실행 결과: P1 빌드에서 #571은 5.3 / 6.8 / 6.4 ms로 3회 모두 실패(기준 3 ms), #493은 3회 중 1회만 통과(실패 시 2.0–2.8 ms, 기준 2.0 ms). **P1 이전 main 체크아웃 빌드(12/7)**도 같은 3회에서 #571은 4.4 / 3.5 / 3.0 ms로 3회 모두 실패, #493은 1회만 통과해 같은 양상입니다. 측정 PC는 노트북 RTX 3070이고 유휴 상태에서도 배경화면 프로그램 때문에 GPU 사용률이 52%여서, 두 시험은 P1과 무관한 환경성 기존 실패로 판단했습니다(P1은 렌더·스트리밍·메시 로더 코드를 수정하지 않음).
- Vulkan 검증: 검증 레이어를 켠 GPU 시험(`validation_error_count() == 0` 단언 포함)은 위 #31 외에는 모두 통과해, 검증 오류는 0건입니다. #31은 검증 오류 단언에 도달하기 전에 중단됩니다.

## 5. 잔여 위험·한계
- 품질 지표 기본 한도는 이 저장소의 레시피·합성 메시로 정했습니다. 실제 CSG 소품(정낭 돌담)은 핀치·슬리버 한도를 넘으며, 이를 결함으로 볼지 한도를 조정할지는 아트 검수 기준이 필요합니다. 길고 가는 원기둥(높이/반지름 > 약 20, 32분할)의 측면도 슬리버로 잡힙니다.
- 레시피의 박스 투영 UV는 의도적으로 타일링되므로 UV 겹침은 레시피에서 기본 비활성, `.glb`에서는 기본 활성입니다(레시피에서 내보낸 `.glb`를 검사하면 겹침으로 보고됨).
- `suggested_patches`는 한도 면제만 제안하며 기하 수정(베벨·재분할)은 제안하지 않습니다.
- `mesh.shape_diff`는 실루엣만 비교합니다(내부 오목·깊이 정보 없음). 스케일 없는 단일 뷰의 모호성(§3.2)이 남으며, 작업 해상도를 512로 올리면 Debug에서 1초 이상 걸립니다(Release는 기준 내).
- `batch.run`은 순차 실행이며 스텝 간 병렬화·타임아웃·취소는 없습니다. 스텝 출력은 메모리에 모두 유지됩니다(스텝 32개 상한, 요청 2 MiB 상한).
