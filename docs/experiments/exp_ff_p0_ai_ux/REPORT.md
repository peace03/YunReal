# 실험 보고서: FormFrame 기법 로드맵 P0 — 룩 프리셋 · `camera.frame_qa` · AI용 JSON 응답 규약

## 1. 범위와 클린룸 원칙
- 목표: AI 에이전트가 씬을 만들고 검수하는 UX 개선 3건(룩 프리셋, 렌더 없는 카메라 구도 검사, 도구 3단계 조회 + 공통 QA 게이트 응답).
- 클린룸: 외부 AGPL-3.0 저장소의 소스·스키마·파일은 열람·복사·링크하지 않았습니다. 과제 요구사항과 표준 그래픽스 지식(핀홀 투영, 근평면 클리핑, AABB 거리, RFC 6902)만으로 YunReal 컴포넌트 필드에 맞춰 새로 설계했고, 프리셋 수치는 모두 이 저장소의 필드 범위에서 직접 정했습니다.
- 레이어: 프리셋 레지스트리·프레임 QA는 `yr_scene`(L3), MCP 도구·게이트는 `yr_ai_bridge`(L4, `yr::scene` 링크 추가), 런타임은 지형 높이 훅만 연결했습니다. 기존 씬 JSON·MCP 호출자와 하위호환입니다(새 인자는 모두 선택, `render.capture_aov` 응답·`mesh.lint` 기본 응답은 그대로).

## 2. 변경 요약
| 영역 | 파일 |
|---|---|
| 룩 프리셋 | `engine/scene/include/yunreal/scene/look_preset.hpp`, `engine/scene/src/look_preset.cpp`, `look_builtin.hpp` |
| 프레임 QA | `engine/scene/include/yunreal/scene/camera_frame_qa.hpp`, `engine/scene/src/camera_frame_{qa,fix,scene,math}.*` |
| MCP | `engine/ai_bridge/src/{mcp_look_tools,mcp_frame_qa_tool,mcp_meta_tools,look_live,qa_gate}.*`, `mcp_default_tools.cpp`, `mcp_mesh_tools.cpp`, `review_pack.cpp` |
| 훅/공개 헤더 | `McpEngineHooks::terrain_height_fn`, `ReviewPackReport::{look_preset,look_restored}`, 런타임 `runtime_mcp_bridge.cpp` 연결 |
| 시험 | `tests/unit/scene_script/test_look_preset.cpp`, `test_camera_frame_qa.cpp`, `tests/unit/ai_bridge/test_look_qa_tools.cpp`, `tests/unit/runtime/test_runtime_look_preset.cpp` |
| 문서 | `docs/architecture/05-ai-bridge-and-mcp.md` §7 |

## 3. 항목별 실측과 판정
### 3.1 시네마틱 룩 프리셋 — **성공**
- (a) 병합 단위 시험 통과: `cine_golden_hour` + `{"post_process_volume":{"exposure_ev":1.5},"sun_elevation_deg":20,...}`에서 노출은 override(1.5), 톤맵 look·블룸·화이트밸런스·태양 색은 프리셋 값 유지, 태양 피치 -20/요 250. 알 수 없는 필드·타입 오류·없는 프리셋·불량 팩은 거부(팩은 전부 또는 전무).
- (b) GPU(Vulkan 검증 켬, 192×108, 24프레임) `studio_pbr` / `cine_golden_hour` / `jeju_morning_haze`: 픽셀 평균 절대차 studio–golden **38.8**, studio–haze **40.9**, golden–haze **19.3** (0~255). 평균 RGB studio (181,194,208) → golden (148,145,147): R/B 0.87 → 1.01로 따뜻해짐. 캡처 3회 뒤 라이브 엔티티 JSON이 캡처 전과 동일, 룩 없는 렌더 전/후 평균 차 < 1.0, `validation_error_count() == 0`.
- MCP: `look.list_presets`, `scene.apply_look_preset`, `render.capture_aov`/`render.capture_review_pack`의 `look_preset`·`look_overrides`·`look_pack_path`. 캡처 실패 경로에서도 복원됨을 시험했습니다. 팩 경로는 `.json`·256 KiB 상한과 기존 경로 정책(루트 밖/`..` 거부)을 적용합니다.

### 3.2 `camera.frame_qa` — **성공**
- (a) 시간(Debug, 빌드 최적화 없음, 상자 45개 씬, 7회 중앙값): 단일 샷 **0.03 ms**, 30키프레임 워크스루 **0.93 ms** (기준 < 5 ms). 렌더 0회.
- (b) 의도적 결함 탐지: 지형 아래·벽 내부·벽 근접(근평면 관통), 피사체 프레임 밖/뒤/가장자리 걸침, 점유율 과소·과대, 수평 기울기 — 시험 전부 탐지. 정상 샷은 실패 0건. 7종 결함 시퀀스에서 정상 샷 1개만 통과.
- (c) `suggested_patches`(MCP) 또는 `fixes`(코어) 적용 후 재검사 `passed == true`: 코어 7샷 시퀀스 전부 `resolved`, MCP 경로(벽 안 + 롤 8도 카메라 → 패치 적용 → 재검사 통과)로도 증명.
- 씬 비수정(시험에서 호출 전후 엔티티 동일), 입력 검증(NaN/FOV/여백 범위/빈 시퀀스).

### 3.3 JSON 응답 규약 + `tools.*` — **성공**
- (a) 등록 도구 전부가 `tools.index → domain → describe → template`로 조회됨(도메인 합계 = `list_tools()` 크기, 시험으로 전수 확인). `tools/list` 14,485 B 대비 index+domain(scene)+describe(scene.patch) 2,922 B → **79.8% 절감**(기준 70%). 나중에 등록된 도구도 포함됩니다.
- (b) `output_mode:"gate"`: 결함 40개짜리 `mesh.lint`와 실패 30샷 `camera.frame_qa`(`max_issues` 1/8/50)에서 모두 **≤ 1,800 B**, 초과분은 `omitted_count`에 기록(패치가 잘리면 `omitted_patches`). 통과 시 150 B 미만.
- (c) 기존 MCP·런타임 시험 전부 통과(아래).

## 4. 빌드·시험
- Debug 전체 빌드 `/W4 /WX`: 경고 0, 오류 0. ctest **632/632 통과**(기존 614 + 신규 18 케이스).
- Release 빌드(`windows-msvc-release`): 1701 단계 전부 성공, 오류·경고 0. Release에서 `[frame_qa],[look]` 시험 9케이스 통과, 프레임 QA 단일 샷 중앙값 **0.0027 ms**, 30키 **0.076 ms**. (Release ai_bridge 시험 실행 파일은 ctest가 설정하는 DLL 경로 없이 직접 실행하면 DLL 로드에 실패해, Release 전체 ctest는 돌리지 않았습니다.)
- Vulkan 검증 오류: 룩 GPU 시험(`validation_error_count() == 0`)과 기존 GPU 시험 전체에서 0.

## 5. 잔여 위험·한계
- 프레임 QA의 AABB는 `scene.place_grounded`와 같은 단위 상자 가정(임의 메시 경계·부모 Transform 미반영). 거대한 비정형 메시는 부정확할 수 있습니다.
- 룩 적용은 `/entities` 교체 패치(월드 재구성)라서 캡처 중 스크립트·물리 상태가 초기화될 수 있습니다(복원 후에도 이 상태는 재구성된 값). 대규모 씬에서 비용이 큽니다.
- 동적 하늘/구름을 쓰는 프리셋은 GPU 비용이 큽니다. `look_pack_path`는 호출마다 파일을 다시 읽습니다.
- `mesh.lint`의 `suggested_patches`는 면제(`allowed_overlaps`/`anchored_parts`)만 제안하며 기하 수정안은 없습니다.
- 룩 시각 품질(프리셋 수치의 미적 타당성)은 사람이 검수하지 않았고, 픽셀·색 방향성만 시험했습니다.
