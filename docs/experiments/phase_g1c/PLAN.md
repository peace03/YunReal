# Phase G1-c(항목 236) 계획 — 멀티 씬 전환·스트리밍

- 결과: [`LOG.md`](LOG.md), 한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md), 수치 원본: `results/`, 캡처 원본: `C:\Users\yph20\AppData\Local\YunReal\phase_g1_shots\g1c_*.png`.

## 1. 데이터 수명

| 구분 | 내용 | 소유 |
| --- | --- | --- |
| Persistent World | 진행도, 인벤토리, 믹서 볼륨, 설정, 다른 레벨 엔티티 참조 | `world_stream::PersistentWorld` |
| 레벨 한정 | ECS 엔티티, 물리 바디, NavMesh, 스크립트 바인딩, 지형·식생·캐릭터·포렌식 GPU 자원, 모델·텍스처 캐시 | `EngineRuntime::Impl`, 교체 때 정리 |

씬 간 참조는 `EntityGuid`(레벨 ID + 장면 ID의 해시)로만 저장한다. 살아 있는 레벨 안에서는 세대가 있는 `LevelEntityHandle`로 바꿔 쓰고, 교체하면 이전 핸들은 모두 무효가 된다.

## 2. 전환 순서

`Loading`(워커: JSON 해석·메시·텍스처·콜라이더(Jolt 모양 포함)·캐릭터·글꼴·지형·식생, 렌더 스레드: 프레임당 예산 안에서 업로드) → `Covering`(페이드 또는 문 닫힘) → `Swapping`(검증 → 되돌리기 스냅샷 → 교체, 프레임당 한 단계) → `Warming`(은폐된 채 파이프라인·지연 빌드가 끝날 때까지) → `Revealing` → `Completed`. 실패하면 이전 레벨로 되돌린다.

## 3. GPU 자원

- 이전 레벨의 버퍼·텍스처는 마지막 제출 값과 함께 `DeferredDestroyQueue`에 넣고, 그래픽스 큐 타임라인 세마포어가 그 값을 지난 뒤 파괴한다.
- 컴퓨트·RT(레이 쿼리) 파이프라인은 저널로 남겨 로딩 중 워커가 `VkPipelineCache`에 미리 컴파일한다.

## 4. G1-b(흐름 화면)와의 접점

`EngineRuntime::begin_scene_transition` · `cancel_scene_transition` · `scene_transition()`(진행률 0~1, `cover` 0~1, `gameplay_blocked`) · `scene_transition_events(after)`(커서 방식, 읽어도 사라지지 않음). 로딩 화면 자체는 G1-b가 그린다.

## 5. 검증

전환 60회 메모리·객체 수, 단계별 최대 프레임 시간(1080p), Vulkan 검증 오류, 전환 전/후 캡처, 기능을 쓰지 않을 때 0픽셀, `perf_gate`, 디버그 전체 테스트.
