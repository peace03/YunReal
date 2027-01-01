---
name: yunreal-game-brief
stage: [plan]
triggers: [게임 아이디어, game idea, 게임을 만들고, 게임 만들, make a game, new game, 새 게임, 브리프, brief, 기획, 피치, pitch, 프로토타입, prototype, greybox, 그레이박스, 수직 슬라이스, vertical slice, 첫 슬라이스, playable version, 플레이 가능한]
summary: 아직 장면이 없는 새 게임: 질문 1라운드 → 1페이지 브리프 → 첫 수직 슬라이스 빌드·게이트
references: [game-brief.template.md, references/brief-guide.md]
description: YunReal 새 게임의 시작점 — 아이디어 한 줄에서 질문 1라운드(7문항) → 1페이지 design/brief.md → 첫 3D 수직 슬라이스 자동 빌드(scripts/brief_to_slice.py) → 품질 게이트·개선 루프 보고. Use when the user pitches a new game idea, asks for a game brief / prototype / first vertical slice, or says "make me a game where ...".
---

# yunreal-game-brief — 아이디어 → 브리프 → 첫 수직 슬라이스

`yunreal-expert` 라우터 앞단이다. 장면 없이 새 게임을 시작할 때 먼저 쓴다. 7문항 상세·카메라 결정·빌드 옵션은 [`references/brief-guide.md`](references/brief-guide.md), 템플릿은 [`game-brief.template.md`](game-brief.template.md)를 읽는다.

## 언제

- "OO 같은 게임 만들어 줘", "게임 아이디어", "브리프 / 프로토타입 / 수직 슬라이스부터".
- 기존 `design/brief.md`를 고쳐 슬라이스를 다시 빌드할 때.

## 절차

1. **질문 1라운드(7문항)**: 이미 답한 것은 빼고 남은 항목(피치·장소·반복 행동·분위기·팔레트·구역 수·그림체/시점)만 기본값과 함께 한 번에 묻는다.
2. **1페이지 브리프(`design/brief.md`) 작성**:
   - `In your words`에는 사용자 말을 그대로 기록한다. 미지정 값은 `*(guessed)*`, 위임은 `*(provisional)*`.
   - `game-fun-mechanics`를 적용해 `python -P scripts/game_fun.py --brief design/brief.md`를 실행한다(`design/tuning/fun_tuning.json` 및 금지 체크리스트 생성).
   - **착수 전 점검(《The Art of Game Design》 원리 반영)**: Toy First(30초 조작 재미), 4대 요소(메커닉·스토리·미학·기술) 정합성과 통합 테마, 우아함·흥미 곡선·퍼즐 4원칙, 착수 전 5필터를 확인한다.
   - `Camera` 줄에 구도·렌즈·대화 축·흔들림 상한을 한 줄로 적는다.
3. **그레이박스 수직 슬라이스 빌드·판정**(릴리스 플레이어 필요):
   - `. .\scripts\vulkan_env.ps1; python -P scripts/brief_to_slice.py --brief design/brief.md --out <슬라이스 폴더> [--seed-defect]`
   - 엔진 MCP만 사용해 장면을 만들고(`scenes/`), 걷기 점검·품질 게이트·자동 개선 루프를 거쳐 `<out>/report.json`을 생성한다(`design/`가 있는 프로젝트는 `qa/gates/<out 이름>/report.json`·`gate.json`, 튜닝은 `design/tuning/fun_tuning.json`).
   - 그림체·투영은 `render.set_style_preset`·`camera.set_projection` 후 `scene.save`로 반영한다.
4. **보고 및 반복**: 처음→최종 점수, 소요 시간, 캡처 2장, 추정값 목록을 보고하고 바꿀 것 하나만 묻는다. 답을 `In your words` 아래 `After play:`와 `design/changes.md`에 남기고 Build hints를 고쳐 3단계를 다시 돈다.

## 금지 게이트

- 손으로 장면 JSON을 직접 작성하지 않는다(반드시 엔진 MCP 경유).
- 착수 전 5필터와 `game_fun.py` 금지 체크리스트를 건너뛰지 않는다.
- 1페이지 브리프를 장문 설계서로 늘리거나, 질문을 여러 라운드로 끌지 않는다.

## 연계

- 재미 메커닉·디자인 원리: `game-fun-mechanics`. 서사·분기: `story-narrative-spec`. UI 규칙: `ui-layout-spec`.
- 무료 에셋: `yunreal-asset-mesh`. 슬라이스 이후: `yunreal-expert`, `yunreal-quality-loop`, `yunreal-scene`, `yunreal-perf`, `yunreal-audio`.
