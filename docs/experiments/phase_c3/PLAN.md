# Phase C 묶음 3 (항목 196) 계획 — 우프실론 청각 스텔스 AI·동적 NavMesh/ORCA·도입·탈출 수직 슬라이스

- 기준: `origin/main` `8364d19`(묶음 2 병합본). 설계 참고: 2026 시스템·물리·기계 적용안(Jolt 강체 뼈대, AI_SENSOR 레이어, P99 QA), 묶음 1·2 PLAN/LOG/IMPOSSIBLE.
- 원본 게임의 이름·에셋·레벨·문구·괴물 디자인은 쓰지 않는다. 해저 기지에서 "소리를 듣고 쫓아오는 추적자를 피해 탈출한다"는 장르 문법만 자체 절차 생성 에셋(`self-generated`)과 허용 라이선스 라이브러리로 재현한다.
- 모든 새 기능은 **기본 꺼짐**이다. 새 컴포넌트(`AiNavigation`·`AiDirector`·`AiStalker`)가 없는 장면은 AI·NavMesh 코드를 한 줄도 타지 않고, 기존 장면은 기준과 비트 동일해야 한다(경로 D·우프실론 v1/v2 0픽셀 비교).

## 1. 설계

| 축 | 위치(레이어) | 내용 |
| :--- | :--- | :--- |
| 외부 라이브러리 | `cmake/Dependencies.cmake`, `THIRD_PARTY_LICENSES.md`, ADR 0001 | Recast/Detour v1.6.0(**zlib**, `Recast`·`Detour`·`DetourTileCache`·`DetourCrowd` 소스를 직접 정적 타깃으로), RVO2 v2.0.2(**Apache-2.0**, ORCA). 둘 다 `DOWNLOAD_ONLY` + `/W0` |
| 동적 NavMesh | 새 `yr_navigation`(L2, `yr_core`만 의존) `navmesh.hpp` | 정적 박스·삼각형 → 타일 NavMesh(Recast, 타일 4 m). 동적 장애물(문짝 박스)이 바뀌면 **겹친 타일만 재빌드**(프레임당 타일 예산). 경로 질의(`findPath`+`findStraightPath`), 표면 이동(`moveAlongSurface`), 시드 기반 무작위 점 |
| 군중 회피 | `yr_navigation` `crowd.hpp` | RVO2 ORCA 래퍼(에이전트 반지름·최대 속도·시간 지평선), NavMesh 경로의 선호 속도 → ORCA 속도 → NavMesh 표면에 투영 |
| 청각 브리지 | `yr_audio`(L2) 새 헤더 `hearing.hpp` | `query_sound_attenuation(geo, source, listener, source_db)`: audio_2026의 `AcousticGeometry` BVH와 `find_sound_path`(차폐 투과·Maekawa 회절)를 그대로 써서 들리는 크기(dB)·겉보기 위치·경로 종류를 돌려준다. 오디오 스레드와 무관한 순수 함수 |
| AI 디렉터·추적자 | 새 `yr_ai`(L2: `yr_core`·`yr_ecs`·`yr_audio`·`yr_navigation`) `ai_world.hpp` | **디렉터**(긴장도·단계 dormant/build_up/peak/relax, 접근 허용 반경, 힌트)와 **추적자**(patrol → investigate → search → chase → return, 디렉터 명령 retreat) 분리. 청각은 위 브리지, 시각은 같은 BVH 가림 광선 + 시야각. 난수는 디렉터·추적자별 시드(splitmix64), 엔티티는 id 정렬 순회 → 결정론 |
| ECS 연결 | `yr_ecs`(L1) 새 컴포넌트 `AiNavigation`·`AiDirector`·`AiStalker`, 스키마·d.ts | 라이브 상태(단계·긴장도·상태·목표·들은 크기)는 컴포넌트에 되써서 델타 세이브에 실림 |
| 런타임 | `yr_runtime`(L4) `runtime_ai.cpp`, MCP `ai.status`·`ai.noise`·`nav.path` | 고정 스텝마다(물리·기계 뒤) 소음 수집(플레이어 발소리 = 이동 속도, 압력 문 단계 이벤트, 충돌 임펄스, MCP 주입) → AI 스텝. 메인 스레드 비용(NavMesh 재빌드·경로·회피·청각 각각) ms·P99 기록 |
| 수직 슬라이스 | `samples/upsilon/upsilon_v3.yun.scene.json`(생성기 `gen_upsilon_v3.py`, v2 위에 덧씀) | 도입(복도) → 밸브 → 압력 문(문 소리가 추적자를 깨움) → 기계실 → 단말기 방(케이블 플러그 = 탈출 해치 해제 트리거) → 복도 역주행 → 에어록 탈출. 추적자 = 절차 CSG 강체 계층(스키닝 없음) + 발광 센서 |

## 2. 대안 비교(LOG.md에 수치, 미달은 IMPOSSIBLE.md)

1. **동적 NavMesh 갱신**: (A) 바뀐 타일만 Recast 재빌드(채택 후보) vs (B) 전체 재빌드 vs (C) 폴리곤 플래그 끄기(재빌드 없음). 지표: 갱신 시간(메인 스레드), 문 닫힘/열림 경로 정합(닫힘 = 경로 없음, 열림 = 통과), 경로 길이 차이.
2. **군중 회피**: RVO2 ORCA(채택 후보) vs DetourCrowd(샘플링 회피) vs 회피 없음. 지표: 64에이전트 교차 시나리오의 겹침 횟수·최소 간격, 도착 시간, 스텝 CPU.
3. **청각**: BVH 경로(차폐·회절, 채택) vs 직선 거리만(벽 무시). 지표: 벽·닫힌 문 뒤 소음에 대한 오탐(들으면 안 되는데 반응) 수, 질의 비용.

## 3. 가드레일과 검증

- 1080p p50 ≤ 15.0 ms(경로 D D12, 조용한 상태), perf_gate P99 통과, 검증 오류 0, 물리 폭발 0, 기존 테스트 통과(지형 G-Buffer 2.0 ms 기존 실패 제외).
- AI·NavMesh CPU는 따로: 우프실론 v3에서 고정 스텝당 메인 스레드 비용 p50·P99·최대(재빌드 순간 포함), 군중 스트레스 시험.
- 끈 상태 비트 동일: 기준 `8364d19` 릴리스 vs 새 릴리스, 경로 D D12 player·review_cam + 우프실론 v1 2시점 + v2 2시점 0픽셀.
- 결정론: 같은 시드 헤드리스 시뮬 2회 궤적 해시 동일, 다른 시드는 다름.
- 수직 슬라이스: 구간별 캡처(전/후 절대 경로 보고, 사본 `%LOCALAPPDATA%\YunReal\phase_c3_shots\`), 구간별 `level.sightline`·Value Check(`debug_view` 1) 지표.

## 4. 리스크

- **범위**: 네 축 모두 "동작하는 최소 + 측정"까지. TileCache·DetourCrowd 경로 추종 같은 확장은 비교에 필요한 만큼만.
- **NavMesh 입력**: 우프실론 정적 충돌체는 전부 박스다. 메시·지형 충돌체는 이번 범위에서 입력하지 않는다(문서화).
- **청각 형상**: 오디오 엔진의 BVH는 오디오 스레드 안에 있다. AI는 같은 `AcousticGeometry`를 메인 스레드에서 따로 만든다(문짝 포함, 해시가 바뀔 때만). 오디오 엔진 쪽 동작은 바꾸지 않는다.
- **추적자 외형**: 스킨 캐릭터·애니메이션 리그 없이 강체 계층 + 절차 보행 흔들림만. 실사 크리처는 IMPOSSIBLE로 기록할 수 있다.
- **경로 D 측정 에셋**: 묶음 1·2처럼 작업 트리 안 git 제외 폴더에서 체인을 다시 돌리고 측정 뒤 삭제.
