# Game Brief: [가제]

<!-- 1페이지 브리프(yunreal-game-brief). 한 화면을 넘기지 않는다. 사용자가 주지 않은 값은 *(guessed)*,
     "알아서"에 대한 답은 *(provisional)*. 표시 없는 값 = 사용자가 말한 값. 머리글 이름은 빌더가 읽으므로 바꾸지 않는다. -->

## In your words
<!-- 사용자의 말과 질문 답을 그대로. 플레이 뒤 피드백은 "After play:"로 시작하는 줄로 덧붙인다. -->

**Pitch:** [한 문장: 누가, 어디서, 무엇을]

**Genre:** [예: 1인칭 탈출 퍼즐, 탐험 수집]

**Controls:** WASD 이동, 마우스 시점, 왼쪽 버튼 잡기·돌리기, Shift 달리기 *(guessed)*

**Mood:** [시간대·날씨·빛]

**Camera:** [구도·렌즈·대화 축. 예: 어깨너머, 35 mm, 대화는 85 mm로 창 반대편에서] *(guessed)*

**Question:** [첫 슬라이스가 답할 질문. 예: "밸브-문 순서가 10분 동안 재미있나?"]

## First minute
<!-- 처음 60초에 보고 하는 것, 첫 보상 순간까지. 짧은 한 문단. -->

## Core loop
- [행동] → [얻는 것] → [다시 하는 이유]

## Goal & fail state
- [목표와 끝나는 조건]

## Fun mechanics
<!-- 비워 둔다. `python -P scripts/game_fun.py --brief <이 파일>`이 장르별 핵심 메커닉 3~5개와 적용 위치를 채운다. -->

## Forbidden checklist
<!-- 위 명령이 선정 메커닉의 금지 항목을 채운다. 완료 전에 하나씩 확인한다. -->

## Slice scope
- [ ] 구역 1: …
- [ ] 구역 2: …

## Avoid
- [사용자가 원하지 않는 것]

## Build hints
<!-- brief_to_slice.py가 읽는 키. 비우면 본문에서 추정한다.
     선택 키: genre(narrative|action|roguelite|racing), mechanics(game-fun-mechanics의 ID 3~5개). -->
- archetype: interior
- zones: 3
- objectives: collect, door
- mood: neutral
- palette: steel, concrete, amber
- seed: 7
