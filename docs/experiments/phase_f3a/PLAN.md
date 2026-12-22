# Phase F3-A(항목 229) 계획 — 모듈러 룸-도어 레벨 생성기 + 서브시스템 인스펙터

- 기준: `origin/main` `52195fa`(Phase F1.5 병합본). 최종 병합 전 최신 `origin/main`에 rebase한다.
- 결과: [`LOG.md`](LOG.md), 미달·한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md), 수치 원본: `results/`, 캡처 원본: `C:\Users\yph20\AppData\Local\YunReal\phase_f3_shots\`.

## 1. `engine/level_gen`(`yr_level_gen`, Layer 2, `yr_core`·`yr_ecs`만 참조, `glaze` PRIVATE)

ProceduralDungeon(MIT, BenPyton/ProceduralDungeon)의 **패턴만** 참고해 C++23으로 처음부터 구현한다(코드 복사 없음).

- **그리드·방 청크(`RoomTemplate`)**: 정수 3D 그리드 `(gx, gy, gz)` + 셀 크기(`unit_size_m`, `room_height_m`), 방 역할(`start`·`corridor`·`junction`·`chamber`·`goal`), 로컬 문 소켓 목록(`cell`, `direction` N/E/S/W, `door_type`), 가중치·수량 제한(`min_count`/`max_count`)·회전(0/90/180/270°). 기본 내장 8종 팔레트 제공 + JSON 커스텀 템플릿 지원.
- **문 연결 정책(`DoorPolicy`)**: `typed`(문 타입 호환성·인접 규칙·목표 방 최소 깊이) 또는 `any`, 루프 연결 확률(`loop_probability`), 연결되지 않은 소켓은 자동으로 실벽 마감.
- **결정론 조립(`DungeonGenerator`)**: `splitmix64` PRNG로 플랫폼 독립 결정론 유지. 점유 그리드 O(1) 겹침 검사 + 백트래킹으로 `overlap_count == 0`, 시작→모든 방 그래프 도달(BFS), 목표 방 배치 보장. 공유 경계 벽은 캐노니컬 에지 키로 1회만 생성(겹침·Z-fighting 제거).
- **3D 실내 장면 조립(`build_scene_document`)**: 바닥·천장(`solid`/`open` 선택)·벽·문틀(좌/우 잼 + 상단 린텔로 보행 가능 개구부 확보)·방별 포인트 라이트·소품(기둥/상자/목표 비콘)·정적 `Collider`·`AiNavigation`·카메라(`MainCamera`·`OverviewCamera`·`GoalCamera`)를 표준 `.yun.scene.json`(`ecs::SceneDocument`)으로 생성.
- **런타임 MCP `level.generate_modular`**: 생성·장면 적용·실제 Recast/Detour `NavMesh` 빌드 및 전 방 경로 검증(`nav_reachable_rooms == room_count`)·Jolt `PhysicsWorld` 바닥/문통과 레이캐스트 검증·선택 파일 저장.
- **단위 시험(`tests/unit/level_gen`)**: 동일 시드 비트 동일성(`layout_hash`·JSON), 다수 시드 겹침 0·전 방 그래프 도달, 문 타입 정책 준수, 루프 생성, 실제 `NavMesh` + `PhysicsWorld` 전 방 보행 가능 및 문 개구부 충돌 검증.

## 2. `engine/inspector`(`yr_inspector`, Layer 1, `yr_core`만 참조, `glaze` PRIVATE)

SubsystemBrowser(MIT, aquanox/SubsystemBrowserPlugin)의 **패턴만** 참고해 C++23으로 처음부터 구현한다(코드 복사 없음).

- **핵심 API**: `ISubsystemAdapter` + `SubsystemInspector` 레지스트리, 타입 메타데이터(`bool`·`int`·`float`·`string`·`vec3`·`action`, 범위·열거형·단위·읽기/쓰기 여부), 조회 시점 스냅샷(`take_snapshot`, 카테고리/서브시스템/활성/쓰기 가능/검색 필터), 속성 조회·단건/일괄 수정(`set_property`·`set_properties`) 및 변경 전/후 기록.
- **기본 꺼짐 0 비용**: `EngineRuntime::Impl`에 지연 생성(`std::unique_ptr<InspectorRuntime>`)으로 두고 `render_frame()`·`step_simulation()` 경로에 훅을 두지 않는다. 첫 `inspector.*` 호출 전까지 메모리·CPU 비용 0, 호출 시에도 조회 시점 스냅샷만 수행한다.
- **연동 서브시스템(8종)**: `physics`(Jolt 중력/통계/스텝 시간), `audio`(마스터 볼륨/음향 옵션/통계), `ai`(디렉터 긴장도·단계/NavMesh 통계/청각 모드), `weather`(상태/강도/전환/입자), `narrative`(그래프 상태/힌트/노드 발화), `coro`(스케줄러 상태/`time_scale`/전체 취소), `renderer`(노출/블룸/안개/TAA/디버그 뷰/프레임 통계), `scene`(엔티티 수/시뮬 시간/`fixed_dt`).
- **런타임 MCP**: `inspector.status`(활성화·해제 토글 포함), `inspector.list`, `inspector.snapshot`, `inspector.set`.
- **단위 시험(`tests/unit/inspector`)**: 기본 꺼짐 상태 검증, 어댑터 등록·필터 스냅샷·타입/범위/열거형 검증·읽기 전용 거부·일괄 수정·JSON 직렬화·런타임 MCP 실시간 조회/수정(`physics`·`audio`·`ai`·`weather`·`narrative`·`coro`).

## 3. 가드레일·검증

- 새 기능 기본 꺼짐 = 기존 장면 렌더링 기준선 대비 0픽셀(비트 동일).
- `perf_gate` PASS(1080p p50 ≤ 15.0 ms), Vulkan 검증 오류 0, 디버그 전체 테스트 통과(기존 terrain G-Buffer 2.0 ms 제외), `/W4 /WX` 경고 0.
- 시각 검증 캡처(`C:\Users\yph20\AppData\Local\YunReal\phase_f3_shots\`):
  1. 모듈러 실내 레벨 1인칭 내부 뷰 + 천장 개방 탑다운 레이아웃 뷰(다중 시드 포함).
  2. 서브시스템 인스펙터 수정 전/후 비교 캡처(날씨·노출·물리 중력 변화 확인).
- 완료 후 `build` 폴더·임시 산출물 삭제, `origin/main` rebase 후 `main` 병합·push.
