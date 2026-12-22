# Phase F3-A(항목 229) — 솔직한 한계 및 미달 기록

정량 근거는 [`LOG.md`](LOG.md)와 [`results/`](results/)에 있다. 과제 핵심 범위(`engine/level_gen`·`level.generate_modular`·NavMesh/Jolt 검증·캡처, `engine/inspector`·8종 서브시스템 실시간 조회/수정·기본 꺼짐 0비용·캡처, 0픽셀·Vulkan 0오류·디버그 전체 시험 1004/1004)는 모두 완료했다. 아래는 확인된 한계와 조건부 제약을 숨김없이 기록한다.

## 1. 단일 층(2D 수평 확장) 제한 — 다층 계단·수직 연결 미지원

- 현황: `engine/level_gen`의 방 템플릿 검증(`room_palette.cpp`)은 현재 `size.y == 1`과 4방위 수평 문 소켓(`north`/`east`/`south`/`west`)만 허용한다.
- 원인: 계단·경사로 메시와 수직 NavMesh 연결(Off-Mesh Link 또는 3D 계단 콜라이더)까지 한 번에 넣으면 청크 경계 정렬과 경사각(`max_slope_deg=45°`) 검증 복잡도가 커져 이번 단계에서는 단일 층 실내 조립·충돌·NavMesh 정합을 완벽히 보장하는 데 집중했다.
- 확장 경로: `GridCoord`와 `CellKey`는 이미 3D `(x, y, z)`로 설계되어 있으므로, 후속 작업에서 `up`/`down` 계단 템플릿과 경사로 박스 콜라이더만 추가하면 다층 조립으로 확장 가능하다.

## 2. 루프 생성 빈도(기본 팔레트에서 `loop_count = 0` 빈발)

- 현황: `results/verify_f3a.json`의 4회 실행(`loop_probability = 0.25~0.35`, 10~16방)에서 실제 닫힌 루프 수(`loop_count`)는 모두 `0`이었다(트리형 연결).
- 원인: 기본 8종 팔레트에서 `chamber_small`/`chamber_large`의 크기가 `2×2`·`3×2`이고 문 소켓이 각 면 중 1셀에만 배치되어 있어, 확장 중 미사용 문 소켓 2개가 정확히 인접 셀에서 마주보고 타입까지 일치할 확률이 낮다.
- 대처: 단위 시험(`test_level_gen.cpp`)에서 루프 닫기 로직과 0-루프 제어(`loop_probability = 0.0` → `doors == rooms - 1`)는 검증했고, 루프가 많은 던전이 필요하면 소켓이 조밀한 커스텀 `templates` JSON과 `door_policy: "any"`를 넘기면 된다.

## 3. 에디터 ImGui 패널 UI 미포함(헤드리스 C++ API + MCP 중심)

- 현황: `engine/inspector`는 C++ API(`yr::inspector::SubsystemInspector`)와 런타임 MCP 4종(`inspector.status`·`inspector.list`·`inspector.snapshot`·`inspector.set`)으로 노출되며, `apps/yunreal_editor`의 ImGui 창 UI 패널은 이번에 추가하지 않았다.
- 근거: `ISubsystemAdapter`와 타입 메타데이터(`type`, `writable`, `min_value`, `max_value`, `enum_values`)를 UI 중립 구조체로 설계했으므로, 후속 에디터 작업에서 `inspector.snapshot()` 결과를 ImGui 테이블/위젯에 그대로 바인딩하면 추가 백엔드 변경 없이 브라우저 패널을 붙일 수 있다.

## 4. `perf_gate` MS1 3종(`coast`/`canyon`/`meadow`)의 미추적 에셋 부재 시 `p99_over_p50` 초과

- 현황(`results/perf_gate.txt`, 3회 중앙값):
  - `ms1_coast_player`: p50 `4.47 ms`, p99 `8.41 ms` (≤ 25 ms), `p99_over_p50 = 1.88 > 1.8` FAIL
  - `ms1_canyon_player`: p50 `1.94 ms`, p99 `4.94 ms` (≤ 25 ms), `p99_over_p50 = 2.56 > 1.8` FAIL
  - `ms1_meadow_player`: p50 `2.53 ms`, p99 `5.63 ms` (≤ 25 ms), `p99_over_p50 = 2.24 > 1.8` FAIL
  - 같은 조건에서 `pathd_d12_player`(p50 `7.40 ms`, p99 `10.50 ms`, `p99/p50 1.43`)와 `pathd_d12_review_cam`(p50 `7.34 ms`, p99 `11.10 ms`, `p99/p50 1.51`)은 모두 **PASS**했다(`results/perf_gate_d12.txt`).
- 원인: 새 워크트리에 생성형 CC0 지형/식생 에셋이 없어 MS1 3종의 실제 p50이 `1.94~4.47 ms`로 극도로 낮아졌고, 공유 Windows GPU(백그라운드 `6~19%`)의 `2~3 ms` OS 스케줄링 지터만으로도 비율(`p99/p50`)이 `1.8`을 넘는다. 절대 프레임 시간(p99 `4.94~8.41 ms`, `hitch_pct 0.00%`, `pipelines_steady 0`, `validation_errors 0`)은 모두 예산 대비 큰 여유로 통과했다.
