# 산출물별 상세 규칙 및 문서 템플릿

## 산출물별 규칙

- **시나리오**: 비트마다 플레이어 행동이 하나 이상 있습니다. 보기만 하는 비트가 2개 이어지면 합치거나 행동을 넣습니다.
- **퀘스트**: 하먼 8칸을 한 줄씩. 목표·실패 조건·보상·세계가 바뀌는 점(`change`)을 적습니다. 바뀌는 것이 없으면 심부름이므로 다시 씁니다.
- **NPC 대사**: 화자의 `말투`·`현재 상태`를 따릅니다. 한 줄에 한 가지 일(정보·관계·선택 중 하나 이상을 움직임). 속마음을 그대로 말하게 하지 않습니다. 선택지는 말 바꾸기가 아니라 태도 차이여야 합니다. 다국어 길이 +30%를 예상합니다.
- **분기 DAG** (`*.yun.narrative.json`, `schema: yunreal.narrative/1`): 노드 `kind`는 `clue`·`deduction`·`dialogue`·`event`·`ending`, 조건은 `requires_all`·`requires_any`·`forbids`·`meter_min`·`meter_max`, 효과는 `sets`·`meter_add`. 사실(fact)은 늘기만 하고 노드는 한 번만 발동합니다. 노드 id 옆에 비트 번호를 비트 시트에 적어 둡니다. 힌트(`hints`)는 암시 → 방향 → 직접 3단계. 엔딩에 못 가는 상태(soft-lock)는 `python -P tools/narrative_verify/narrative_verify.py --help`로 사용법을 확인해 검사하고, 실행 중 확인은 `narrative.status`·`narrative.act`를 씁니다. 예시: `samples/skyline42/narrative/skyline42_hostage.yun.narrative.json`.
- **컷신 비트**: `트리거 / 화면 / 소리 / 대사 / 초 / 건너뛰기 시 남는 사실`. 한 컷신은 감정 전환 하나, 30초를 넘으면 플레이 구간으로 옮길 것을 먼저 검토합니다. 구현은 `yunreal-character-anim`, 숏 구성(180도 법칙·3분할·J/L컷)은 `yunreal-scene`.

## 템플릿

프로젝트의 `design/world-story.md`(또는 별도 `STORY_RULES.md`·`CHARACTERS.md`)에 아래 구조를 둔다.

`STORY_RULES.md`:

```markdown
# STORY_RULES
- 한 줄 로그라인:
- 주제(질문 형태):
- 장르·틀: <뼈대> + <보조>
- 톤 / 금지 소재:
- 세계 규칙 (깨면 안 되는 것):
- 시간순:
- 대사 규칙: 줄 길이 상한, 존댓말·반말, 고유명사 표기
- 복선 장부: | id | 심은 비트 | 거둔 비트 | 상태 |
```

`CHARACTERS.md` (인물마다 한 절):

```markdown
## <이름>
- 핵심 집착: 무슨 일이 있어도 놓지 못하는 것
- 결함: 그 집착 때문에 그르치는 방식
- 말투: 어미·길이·자주 쓰는 말·절대 안 하는 말, 예문 2줄
- 현재 상태: 지금 아는 것 / 원하는 것 / 관계 / 몸 상태 (비트 <번호> 기준)
```

`현재 상태`는 장·퀘스트를 끝낼 때마다 갱신합니다.
