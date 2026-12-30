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

## 가닥 머리카락(Phase J-1)

- 켜기: `SkinnedCharacter.hair` 또는 `character.drive {hair:"hair/j1_ringlets.hair.json"}`. `auto`는 `character.condition {hair:{...}}`가 캐릭터와 함께 쓴 레시피, 빈 문자열은 끔. 예시 레시피 4종은 `samples/skyline42/hair/`.
- 컬 조절: `curl.shape`(`none`·`helix`·`wave`), `radius_m`, `turns_per_m`, `by_clump`(타래째 말기), `weight`(제 무게로 늘어짐). 길이는 머리카락을 따라 재므로 컬이 셀수록 겉보기 길이가 짧다. 컬 1회전에 점 8개가 필요하고 가닥당 점은 최대 128개다.
- 확인: `character.status`의 캐릭터별 `hair`(가닥 수, 몸 안에 든 점 비율, 길이 오차)와 `hair_strands`·`hair_gpu_bytes`. 얼굴이 화면을 채우면 GPU가 2~11 ms 더 든다. 한계(움직임 없음 등): `docs/experiments/phase_j1/IMPOSSIBLE.md`.

## 파라메트릭 신체와 리타깃(Phase J-2)

- 몸 만들기: `pack:body`의 `mhr_body.py make --preset tall_slim` 또는 `--height`·`--build`·`--legs`·`--waist` 등 → `.source.json` + `.body_measurements.json`. MHR(Apache-2.0) 파생물은 커밋하지 않고, 배포할 때 라이선스 고지를 함께 넣는다. 사용법은 `packs/body/README.md`.
- 엔진 캐릭터로: `character.condition`. 치수가 있는 소스는 `target_height_m`을 생략해야 제 키가 유지된다.
- 다른 캐릭터의 클립: `character.condition {retarget:[{source_path, clips, joint_map}]}` → `rt_<클립>`. `report.retargeted`의 발목 오차(걷기 5 mm 이하가 정상)와 발 미끄러짐을 본다. 한계: `docs/experiments/phase_j2/IMPOSSIBLE.md`.
- 큰 굽힘과 관통(Phase J-2b, 모두 기본 꺼짐): `mhr_body.py make --uv --correctives` → `character.condition {twists_per_bone:3}` → `character.drive {pose_correctives:1, joint_limits:true, self_collision:true}`. 자세 보정은 한 명에 CPU 약 0.6 ms라 가까운 주인공에만 쓴다. `self_collision`은 손 위치를 바꾸므로 물건을 잡는 클립에는 끈다. 한계: `docs/experiments/phase_j2b/IMPOSSIBLE.md`.

## 피부·눈, 의복 다시 맞추기(Phase J-3)

- 켜기: `SkinnedCharacter.skin` 또는 `character.drive {skin:"skin/j3_natural.skin.json"}`, 빈 문자열은 끔. 레시피의 `tone`에서 피부색, `eyes`에서 `iris`·`pupil`·`gaze_deg`, `scatter`에서 번짐 폭을 바꾼다. 확인은 `character.status`의 `skin_draws`.
- 몸 치수가 바뀐 의복: `packs/garment/tools/garment_refit.py --measurements body.json`(`packs/garment/README.md`). 한계: `docs/experiments/phase_j3/IMPOSSIBLE.md`.
- 표정 주름·속눈썹: 레시피 `skin/j3b_expressive.skin.json`(`wrinkles{strength}`, `lashes{enabled}`). `facial.set`으로 표정을 준 뒤 얼굴 카메라로 확인한다. 긴 머리 근접이 느리면 `hair/j3b_long_wavy_fast.hair.json`처럼 `performance`를 켠다(`min_width_px`가 크면 거칠어짐). 새 체형 의복은 `garment_refit.py --grade`, 메시가 다른 몸은 `--base-character`도. 수치·한계: `docs/experiments/phase_j3b/`.
- 얼굴 비율(Phase J-4): `character.drive {face:"face/ea_youth_natural.face.json", skin:"skin/j4_youth.skin.json", hair:"hair/j4_layered_bob.hair.json"}`. `face`는 비율·눈·코·입 프리셋이며 `character.status`의 `face`에서 조형 전후 치수(mm)를 확인한다. 쌍꺼풀 높이는 `.face.json`의 `lids.crease_mm`과 `.skin.json`의 `portrait.crease_mm`을 같게 둔다. 눈구멍이 없는 메시(MHR)에는 적용되지 않고 원래 얼굴로 그린다. 보정할 때는 `docs/experiments/phase_j4/tools/j4.py look`으로 정면·45도·측면·표정을 함께 본다. 각진 능선은 `mesh.fairing`(1 권장)으로 없애고, 치아는 `.skin.json` `portrait.teeth`, 다발 앞머리는 `.hair.json` `style.bangs_wisps`로 켠다(Phase J-4b, 모두 기본 꺼짐). 수치·한계: `docs/experiments/phase_j4/`, `docs/experiments/phase_j4b/`.

## 불쾌한 골짜기 3D 머리(오프라인 도구)

- 쓸 때: 사람 같지만 어딘가 어색한 머리가 **필요한** 경우(공포, 안드로이드, 인형, 마네킹). 실사 주인공 얼굴에는 쓰지 않는다. 실사 목표로는 실패 판정을 받았다.
- 사진 없이: `python tools/uncanny_head/run.py <face_source> <work> tools/uncanny_head/example.json head <이름> [시드]` → 같은 인자로 `build` → `check` → `render`. 사진 3장(좌·정면·우) 피팅은 `fit` → `build <이름> fit`.
- 입력 사진의 출처·권리는 사용자가 확인한다. 동의 없는 실존 인물 사진은 쓰지 않는다. `<face_source>`와 `<work>`의 내용은 커밋하지 않는다.
- 결과는 Blender용 메시·가닥이고 엔진 반입은 확인하지 않았다. 단계·입력 형식·라이선스·한계: `docs/research/uncanny-valley-head-modeling.md`.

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

- 무료 리깅 캐릭터(NPC·적군·메카·프로토타입): `opengame-gcd` MCP. 선택 기준·재배포 금지·현재 한계는 `yunreal-asset-mesh`.
- 가져오기·LOD: `yunreal-asset-mesh`. 발소리: `yunreal-audio`(`proc:footsteps`). 성능: `yunreal-perf`.
