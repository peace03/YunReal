---
name: yunreal-character-anim
description: YunReal 캐릭터·애니메이션 — 리그 자동 생성·QA·가중치 편집, 캐릭터 Conditioner, 클립 가져오기·편집·모션 QA(발 미끄러짐·관절 튐), 캐릭터 구동·상태, ozz SoA 경로, XPBD 의복. Use for character rigs, skinning, animation clips, motion QA, locomotion and cloth.
---

# yunreal-character-anim — 캐릭터·애니메이션

## 언제

캐릭터를 리깅하거나, 걷기·손 뻗기 같은 클립을 다루거나, 모션 품질(발 미끄러짐·관절 튐)을 검사하거나, 의복을 시뮬레이션할 때.

## 절차

1. 메시 정리: `character.condition`(스케일·피벗·본 이름·스킨 가중치 검사).
2. 리그: `rig.auto`(자동 본·가중치) → `rig.qa` → 필요하면 `rig.weight_edit`.
3. 클립: `anim.import` → `anim.edit`(자르기·루프·리타깃) → `anim.qa`(발 미끄러짐, 말단 오차, 관절 각 튐).
4. 실행 확인: `character.drive`(입력 주입) → `character.status`. 장면 시뮬은 `sim.step`.

## E2 교훈(정량)

- ozz 런타임 키 양자화 때문에 ozz 경로와 스칼라 경로 차이는 최대 약 0.6 mm다(1e-5 m 불가, E2 IMPOSSIBLE 1). 리플레이처럼 비트 일치가 필요하면 스칼라 경로(기본값)를 쓴다.
- ThreadFit 의복은 킬(CPU p99 초과·출처 리스크). XPBD 의복이 기준(p50 0.49 ms)이지만 강풍에서 신장·층 역전이 남아 있다.

## 연계

- 가져오기·LOD: `yunreal-asset-mesh`. 발소리: `yunreal-audio`(`proc:footsteps`). 성능: `yunreal-perf`.
