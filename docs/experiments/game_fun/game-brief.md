# Game Brief: Clockwork Arena

**Pitch:** 시계탑 안 투기장에서 태엽 병사의 예고 공격을 읽고 반격한다 *(guessed)*

**Genre:** 액션 전투 *(guessed)*

**Controls:** WASD 이동, 마우스 시점, 왼쪽 버튼 공격, Shift 회피 *(guessed)*

**Mood:** 노을, 따뜻한 빛 *(guessed)*

## Core loop
- 적의 예고를 읽고 반격 → 자원 획득 → 회복과 특수공격 중 선택

## Goal & fail state
- 웨이브 3개를 넘기면 승리, 체력 0이면 실패

## Fun mechanics
장르: action *(guessed)* · 초기 수치: `fun_tuning.json`
- 9. Telegraphed Danger (`telegraphed_danger`) — 구역 1: 적·함정의 모든 공격 (엔진 모듈 미구현(3계층), 게임 스크립트에서 구현)
- 4. Perfect Timing (`perfect_timing`) — 구역 2: 방어·회피·타격 입력 판정 (엔진 모듈 미구현(3계층), 게임 스크립트에서 구현)
- 3. Combo Meter (`combo_meter`) — 구역 1: 전투의 타격 판정 지점
- 7. Hard Counters (`hard_counters`) — 구역 2: 적 스폰 구성
- 8. One Resource, Two Uses (`one_resource`) — 구역 1: 회복과 특수공격 입력

## Forbidden checklist
- [ ] Telegraphed Danger: 같은 예고로 다른 공격을 하지 않는다
- [ ] Perfect Timing: 타이밍 단서를 숨기지 않고 일반 판정을 유지한다
- [ ] Combo Meter: 한 기술 반복만으로 콤보가 유지되지 않는다
- [ ] Hard Counters: 색만 다른 적을 두지 않고 한 수단으로 모두 해결되지 않는다
- [ ] One Resource, Two Uses: 시간 경과 자동 회복을 넣지 않는다

## Slice scope
- [ ] 구역 1: 입구 투기장
- [ ] 구역 2: 태엽실

## Build hints
- archetype: interior
- zones: 2
- objectives: door, valve
- palette: brass, stone, amber
- seed: 7
