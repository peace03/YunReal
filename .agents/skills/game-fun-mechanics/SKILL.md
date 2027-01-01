---
name: game-fun-mechanics
stage: [plan, dev]
triggers: [재미, fun, 메커닉, mechanic, 콤보, combo, 위험 보상, risk reward, 퍼펙트 타이밍, perfect timing, 시너지, synergy, 튜닝, tuning, fun_tuning, toy first, 흥미 곡선, 퍼즐, puzzle]
summary: 재미 메커닉 20종 선별·튜닝 초기값·금지 게이트와 핵심 게임 디자인 원리
references: [mechanics.json, references/mechanics-catalog.md, references/design-principles.md]
description: YunReal 게임의 재미 메커닉 20종, 장르별 선별 매트릭스, 튜닝 초기값, 금지 게이트 및 Toy First·4대 요소·우아함·흥미 곡선·퍼즐 원리. Use when writing or reviewing a game brief / game design, or when a prototype feels boring or repetitive.
---

# game-fun-mechanics — 재미 메커닉과 디자인 원리

YunReal은 ECS(Flecs) + 스크립트(TS·Luau) + 60 Hz 고정 스텝(`yr::FixedStepClock`) 구조다. 원본 데이터는 [`mechanics.json`](mechanics.json), 20종 상세와 엔진 지원 상태는 [`references/mechanics-catalog.md`](references/mechanics-catalog.md), 디자인 원리 상세는 [`references/design-principles.md`](references/design-principles.md)를 읽는다.

## 언제

- `design/brief.md` 작성(`yunreal-game-brief` 2단계), 기획 검수, 프로토타입이 지루하거나 반복적일 때.

## 핵심 디자인 원리 (《The Art of Game Design》 원리 반영)

1. **Toy First**: 목표·점수 없이 30초 조작 자체의 손맛을 그레이박스에서 먼저 검증한다.
2. **4대 요소 정합성·통합 테마**: 메커닉·스토리·미학·기술이 하나의 핵심 경험을 향하도록 맞춘다.
3. **우아함**: 새 버튼을 늘리지 말고 도구·동사 하나에 2~3가지 역할을 부여한다.
4. **흥미 곡선**: 훅(첫 60초) → 상승 파동(긴장·휴식 반복) → 클라이맥스 → 여운 순으로 배치한다.
5. **퍼즐 4원칙**: 목표 즉시 인지, 낮은 첫 행동 장벽, 즉각 진척 피드백, 관찰 가능한 해결 단서.
6. **착수 전 5필터**: 재미·차별성·범위/기술·명확성·완성 가능성을 통과한 뒤 구현에 들어간다.

## 절차

1. 20개를 다 넣지 않고 아래 매트릭스에서 장르별 **핵심 3~5개**만 고른다.
2. `python -P scripts/game_fun.py --brief design/brief.md`를 실행해 `## Fun mechanics`·`## Forbidden checklist`와 `design/tuning/fun_tuning.json`을 생성한다(재생성 `--force`).
3. 수치는 `design/tuning/fun_tuning.json`에서 읽고 코드에 하드코딩하지 않는다.
4. 시간은 60 Hz 고정 스텝(1 s = 60 스텝)으로 센다. 판정은 `onFixedUpdate` / `update`에 둔다.
5. 완료 전 브리프의 금지 체크리스트를 항목별로 확인하고 결과를 `design/core-loop.md`에 반영한다.

## 장르별 자동 선별 매트릭스

| 장르 (`genre`) | 핵심(기본 선정) | 교체 후보 |
| :--- | :--- | :--- |
| `narrative` 탐색·스릴러 | 19 · 20 · 18 · 9 | 17 · 14 · 5 |
| `action` 액션·전투 | 9 · 4 · 3 · 7 · 8 | 10 · 11 · 1 |
| `roguelite` 로그라이트 | 5 · 6 · 2 · 12 · 14 | 15 · 1 · 18 |
| `racing` 레이싱·플랫포머 | 16 · 17 · 1 · 13 · 14 | 3 · 4 · 11 |

브리프 `## Build hints`의 `- genre:` 또는 `- mechanics:`(3~5개)가 추정보다 우선한다.

## 금지 게이트

- Toy First 30초 검증 없이 규칙·콘텐츠를 과적하지 않는다.
- 미구현 3계층 API(InstantRetry, TelegraphStateMachine, TagReactionMatrix, TensionDirector, GhostRecorder)를 있는 것처럼 호출하지 않는다(스크립트로 직접 구현).
- 한 번만 쓰는 전용 도구, 예고 없는 피해, 수치 하드코딩, 금지 체크리스트 미검증을 허용하지 않는다.

## 연계

- 브리프·첫 슬라이스: `yunreal-game-brief`. 전투 타격감: `yunreal-combat-feel`. 서사·분기: `story-narrative-spec`. 장면: `yunreal-scene`. 월드·AI: `yunreal-world`. 플레이테스트·게이트: `yunreal-quality-loop`.
