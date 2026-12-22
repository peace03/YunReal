# Game Brief: Flooding Engine Room

## In your words
"침수되는 잠수함 기관실에서 빠져나가는 1인칭 게임. 압력 밸브를 돌리고 전원 케이블을 꽂아야 격벽 문이 열려."
1) 위 피치 그대로 2) 실내 3) 밸브 돌리기, 케이블 연결, 문 열기 4) 어둡고 차가운 비상등, 안개 낀 듯한 공기 5) steel, rust, crimson 6) 기본값

**Pitch:** 침수되는 잠수함 기관실에서 밸브를 잠그고 전원을 되살려 격벽 문을 열고 탈출한다.

**Genre:** 1인칭 탈출 퍼즐

**Controls:** WASD 이동, 마우스 시점, 왼쪽 버튼 잡기·돌리기, Shift 달리기 *(guessed)*

**Mood:** 어둡고 차가운 비상등, 습한 안개

**Question:** 밸브 → 케이블 → 문 순서가 손으로 만지는 맛이 있는가? *(guessed)*

## First minute
기관실 입구에서 눈을 뜬다. 왼쪽 벽 배관의 빨간 밸브가 보이고, 잡아서 두 바퀴 돌리면 물 새는 소리가 멎는다. 다음 방에서 늘어진 케이블을 터미널 소켓에 꽂는다.

## Core loop
- 고장 지점을 찾는다 → 손으로 고친다(돌리기·꽂기) → 다음 격벽이 열린다

## Goal & fail state
- 마지막 격벽 문을 열고 나가면 끝. 실패 조건은 이번 슬라이스에 없음 *(provisional)*

## Slice scope
- [ ] 구역 1: 밸브 방
- [ ] 구역 2: 터미널 방
- [ ] 구역 3: 격벽 문

## Avoid
- 적, 총기

## Build hints
- archetype: interior
- zones: 3
- objectives: valve, terminal, door
- mood: dark cold fog
- palette: steel, rust, crimson
- seed: 11
