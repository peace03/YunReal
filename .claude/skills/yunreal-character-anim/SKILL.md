---
name: yunreal-character-anim
stage: [art, dev]
triggers: [캐릭터, character, 애니메이션, animation, anim, 리그, rig, 스키닝, skinning, bone, 모션, motion, 걷기, walk, 의복, 치마, cloth, 발 미끄러짐, foot slide, ozz, 불쾌한 골짜기, uncanny, 립싱크, lipsync, 표정, facial, 컷신, sequence]
summary: 캐릭터 리그·클립·모션 QA·의복·머리카락·피부/얼굴·립싱크·코루틴/트랙 컷신
references: [references/character-pipelines.md, references/blender-rig-anim-qa.md, references/humanoit-character-qa.md]
description: YunReal 캐릭터·애니메이션 — 리그 자동 생성·QA·가중치 편집, 캐릭터 Conditioner, 클립 가져오기·편집·모션 QA, 캐릭터 구동, XPBD 의복, ARKit 52 얼굴·립싱크, 컷신. Use for character rigs, skinning, animation clips, motion QA, locomotion, cloth, facial blendshapes, lipsync and cutscenes.
---

# yunreal-character-anim — 캐릭터·애니메이션

재봉 의복(I-1b)·가닥 머리카락(J-1)·파라메트릭 신체(J-2)·피부/얼굴(J-3/J-4)·불쾌한 골짜기 머리·얼굴/립싱크/트랙 컷신 세부 옵션은 [`references/character-pipelines.md`](references/character-pipelines.md)를 읽는다.
캐릭터 파이프라인 앞단 `tools/blender_qa/`(리그·스트레스 포즈·루프·리타깃) 호출과 납품 검증은 [`references/blender-rig-anim-qa.md`](references/blender-rig-anim-qa.md)를 참고한다.

## 언제

- 캐릭터를 리깅·정리하거나, 클립 가져오기·리타깃·모션 QA(발 미끄러짐·관절 튐)를 하거나, 의복·머리카락·피부·표정·립싱크·컷신을 다룰 때.

## 절차

1. **메시 정리**: `character.condition`(스케일·피벗·본 이름·스킨 가중치 검사; 치수 소스는 `target_height_m` 생략).
2. **리그**: `rig.auto` → `rig.qa` → 필요 시 `rig.weight_edit`.
3. **클립**: `anim.import` → `anim.edit`(자르기·루프·리타깃) → `anim.qa`(발 미끄러짐·말단 오차·관절 튐).
4. **구동·확인**: `character.drive`(입력·의복·머리카락·피부·얼굴 프리셋 주입) → `character.status` → 장면 시뮬 `sim.step`.
5. **표정·립싱크·컷신**: `facial.status` → `facial.set` / `facial.bake_lipsync` → `facial.play`. 흐름 제어는 `coro.status`·`coro.cancel`, 트랙 컷신(`*.yun.seq.json`)은 `sequence.validate` → `sequence.play` → `sequence.control` → `render.capture_aov`.

## 핵심 기준·제약

- **ozz vs 스칼라**: 비트 일치 리플레이는 스칼라(기본값) 사용(ozz 양자화 차 최대 약 0.6 mm).
- **의복**: XPBD 의복 기준(p50 0.49 ms). `sim.step`은 0.05 s 이하 간격으로 진행.
- **리타깃·자세 보정**: 걷기 발목 오차 5 mm 이하 확인. 자세 보정은 가까운 주인공에만 적용(물건 잡기 클립은 `self_collision` 끔).

## 금지 게이트

- MHR 파생물, `<face_source>`·`<work>`, 오프라인 가중치를 git에 커밋하지 않는다.
- 동의 없는 실존 인물 사진 사용 금지, 불쾌한 골짜기 머리 도구를 실사 주인공에 사용 금지.
- 대량 개체 매 프레임 갱신에 코루틴(`coro.*`)을 쓰지 않는다(ECS 시스템 사용).

## 연계

- 무료 리깅 캐릭터(`opengame-gcd`)·LOD: `yunreal-asset-mesh`. 발소리·TTS: `yunreal-audio`. 숏 문법: `yunreal-scene`. 성능: `yunreal-perf`.
- 얼굴·발 접지·의복 맞춤 점검법: [`references/humanoit-character-qa.md`](references/humanoit-character-qa.md).
