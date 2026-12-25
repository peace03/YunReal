---
name: yunreal-character-anim
description: YunReal 캐릭터·애니메이션 — 리그 자동 생성·QA·가중치 편집, 캐릭터 Conditioner, 클립 가져오기·편집·모션 QA(발 미끄러짐·관절 튐), 캐릭터 구동·상태, ozz SoA 경로, XPBD 의복, ARKit 52 얼굴 블렌드셰이프·립싱크 베이크, 코루틴 컷신·대화. Use for character rigs, skinning, animation clips, motion QA, locomotion and cloth, facial blendshapes, lipsync and coroutine cutscenes.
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

## 재봉 의복(Phase I-1b)

- 만들기: `pack:garment`의 `garment_gen.py`(캐릭터 GLB 실측 → 패턴) → `fabric_bake.py`(면 저지·데님 PBR). 사용법은 `packs/garment/README.md`.
- 입히기: `SkinnedCharacter.garments` 또는 `character.drive {garments:"garments/pants.garment.json,garments/tshirt.garment.json"}`(안쪽 옷부터). 벗기기는 빈 문자열. 비용은 `character.status`의 `garment_ms`.
- `sim.step`은 1스텝씩, 매번 프레임을 그린다. 0.05초를 넘겨 건너뛰면 천이 드레이프에서 다시 시작한다. 한계: `docs/experiments/phase_i1b/IMPOSSIBLE.md`.

## 얼굴·립싱크·컷신(F2-a)

1. 얼굴 상태: `facial.status`(셰이프 수·적용 대상·업데이트 ms). 처음 `facial.*`를 부르기 전엔 런타임 상태가 없다(기본 꺼짐, 0픽셀). 첫 프레임 전이면 `render.profile_frame`을 한 번 돌린다.
2. 즉석 표정: `facial.set`(`weights`·`viseme`·`emotion`/`strength`·`auto_blink_s`, `clear`로 원상 복귀).
3. 립싱크: `audio.tts`(캐시 적중에도 `phonemes`·`spans`가 온다, 항목 225) → `facial.bake_lipsync`(WAV+음소 → `*.yfacial.json`, 오디오 1초당 약 10 ms) → `facial.play`. A2F 품질 베이크는 `pack:lipsync`(`packs/lipsync/README.md`, 오프라인·가중치 로컬 전용).
4. 컷신·대화: `coro.demo`(지연→비동기 로드→재생→대사 종료/타임아웃 `race`), 실행 중 목록 `coro.status`, 취소 `coro.cancel`, 비용 `coro.bench`(1000 프로세스 tick p50 0.046 ms). 스크립트는 `ctx.coro.wait/nextFrame/until`.
5. 트랙 컷신(항목 239): `*.yun.seq.json`(카메라·애니메이션·자막·음성·립싱크·조명·이벤트)을 쓰고 `sequence.validate` → `sequence.play {paused:true, watch:true}` → `sequence.control seek` → `render.capture_aov`로 확인한다. 건너뛰어도 꼭 일어나야 하는 이벤트에만 `mandatory`를 붙인다. 시작 지점은 `TriggerVolume.sequence`. 예: `samples/skyline42/sequences/terrace_standoff.yun.seq.json`.
- 코루틴은 연출·흐름 제어용이다. 1만 개가 매 프레임 깨면 tick 약 0.9 ms이므로 대량 개체 갱신은 ECS 시스템으로 한다.
- 소프트 조직(D1-b)과 얼굴 모프는 함께 쓴다(항목 225: 모프 → 스키닝 → 소프트 델타, 눈꺼풀·입술은 핀, 볼·턱선만 탄성). `facial.set`의 `shading:false`는 모프 노멀·눈꺼풀 음영을 끄는 비교용이다.
- A2F v3.0(게이트 모델)은 v2.3보다 개구가 크지만 시간·VRAM이 더 든다. 측정·한계: `docs/experiments/phase_f25/LOG.md`, F2-a는 `docs/experiments/phase_f2a/LOG.md`.

## 연계

- 가져오기·LOD: `yunreal-asset-mesh`. 발소리: `yunreal-audio`(`proc:footsteps`). 성능: `yunreal-perf`.
