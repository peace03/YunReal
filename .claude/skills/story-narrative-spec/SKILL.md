---
name: story-narrative-spec
stage: [plan]
triggers: [스토리, 시나리오, 퀘스트, 대사, 분기, 컷신, story, plot, quest, dialogue, narrative, 비트 시트, 복선, CHARACTERS, STORY_RULES]
summary: 게임 시나리오·퀘스트·NPC 대사·분기 DAG·컷신 비트 작성과 4개 검수 게이트
references: [references/frameworks.md, references/templates-and-rules.md]
description: 게임 시나리오·퀘스트·NPC 대사·분기 DAG·컷신 비트를 정해진 서사 틀로 쓰고 검수한다 — 비트 시트 선작성, 4개 검수 게이트, STORY_RULES.md·CHARACTERS.md 템플릿. Use whenever writing or reviewing game story, scenario, quest, NPC dialogue, branching narrative or cutscene beats.
---

# story-narrative-spec — 게임 서사 작성·검수

틀 단계 정의는 [`references/frameworks.md`](references/frameworks.md), 산출물별 상세 규칙·템플릿은 [`references/templates-and-rules.md`](references/templates-and-rules.md)에 있습니다. 고른 틀의 절만 읽습니다.

## 언제

- `design/world-story.md`, 시나리오, 퀘스트, NPC 대사, 분기 DAG(`*.yun.narrative.json`), 컷신 비트를 쓰거나 검수할 때.

## 절차

1. 프로젝트의 `design/world-story.md`(또는 `STORY_RULES.md`·`CHARACTERS.md`)를 읽습니다. 없으면 템플릿으로 먼저 만들고 미지정 값은 `*(guessed)*`를 붙입니다.
2. 아래 표에서 장르에 맞는 틀 2개(뼈대 + 보조)를 고릅니다.
3. **비트 시트를 먼저 씁니다.** 비트마다 `번호 / 틀의 단계 / 장소 / 일어나는 일 / 플레이어 행동 / 긴장 0~5 / 복선` 한 줄.
4. 비트를 시나리오·퀘스트·대사·분기 DAG·컷신 비트로 풉니다(분기 soft-lock은 `tools/narrative_verify/narrative_verify.py`, 실행 확인은 `narrative.status`·`narrative.act`).
5. 검수 게이트 4개를 통과시키고 결과를 보고합니다. 장·퀘스트 완료 시 인물의 `현재 상태`를 갱신합니다.

## 장르별 조합 (뼈대 + 보조)

| 장르 | 뼈대 | 보조 |
| :--- | :--- | :--- |
| 액션·어드벤처 | 영웅의 여정 12 | Save the Cat 15 (페이싱) |
| RPG | 영웅의 여정 12 (본편) | 하먼 8 (서브퀘스트) |
| 추리·수사 | 3막 | 프라이탁 (단서 상승·폭로) |
| 공포·서바이벌 | 프라이탁 | Save the Cat 15 (조여 오는 구간) |
| 내러티브·비주얼 노벨 | Save the Cat 15 | 픽사 22 (인물·감정 점검) |
| 퍼즐·캐주얼 | 하먼 8 | 픽사 22 (압축·명료성) |
| 로그라이트·반복형 | 하먼 8 (한 판) | 3막 (판을 넘는 큰 줄기) |
| 전략·시뮬레이션 | 3막 (캠페인) | 하먼 8 (시나리오 한 편) |

## 검수 게이트 4개

게이트마다 `통과/실패 + 근거 비트·노드 id`를 적습니다. 실패 시 수정 후 그 게이트부터 다시 검증합니다.

1. **비트 준수**: 모든 장면·노드가 비트에 대응하며 누락·역전이 없습니다.
2. **인물 일관성**: 행동·대사가 `CHARACTERS.md`의 집착·결함·말투·현재 상태와 맞고, 변화에 원인 비트가 있습니다.
3. **긴장 곡선·엔딩 훅**: 긴장이 평평하지 않고 정점 전 숨 고르기가 있으며, 끝에 다음을 당기는 질문이 남습니다.
4. **복선·설정 충돌**: 심은 복선은 회수하거나 의도적 미회수로 표기하고, 세계 규칙·시간순 충돌이 없습니다.

## 금지 게이트

- 비트 시트 없이 대사·퀘스트·DAG·컷신을 바로 쓰지 않습니다.
- 플레이어 행동 없이 보기만 하는 비트를 2개 연속 두거나, 세계 변화 없는 심부름 퀘스트를 쓰지 않습니다.

## 연계

- 브리프: `yunreal-game-brief`. 재미·흥미 곡선: `game-fun-mechanics`. 컷신 구현: `yunreal-character-anim`. 숏 구성: `yunreal-scene`. 서사 런타임: `yunreal-world`.
