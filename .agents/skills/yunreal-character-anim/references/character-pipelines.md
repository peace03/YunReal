# 캐릭터 파이프라인 상세 (의복·머리카락·신체·피부/얼굴·립싱크·컷신)

## 1. E2 교훈 (정량)

- ozz 런타임 키 양자화 때문에 ozz 경로와 스칼라 경로 차이는 최대 약 0.6 mm다(1e-5 m 불가, E2 IMPOSSIBLE 1). 리플레이처럼 비트 일치가 필요하면 스칼라 경로(기본값)를 쓴다.
- ThreadFit 의복은 킬(CPU p99 초과·출처 리스크). XPBD 의복이 기준(p50 0.49 ms)이지만 강풍에서 신장·층 역전이 남아 있다.

## 2. 재봉 의복 (Phase I-1b)

- 만들기: `pack:garment`의 `garment_gen.py`(캐릭터 GLB 실측 → 패턴) → `fabric_bake.py`(면 저지·데님 PBR). 사용법은 `packs/garment/README.md`.
- 입히기: `SkinnedCharacter.garments` 또는 `character.drive {garments:"garments/pants.garment.json,garments/tshirt.garment.json"}`(안쪽 옷부터). 벗기기는 빈 문자열. 비용은 `character.status`의 `garment_ms`.
- `sim.step`은 1스텝씩, 매번 프레임을 그린다. 0.05초를 넘겨 건너뛰면 천이 드레이프에서 다시 시작한다. 한계: `docs/experiments/phase_i1b/IMPOSSIBLE.md`.

## 3. 가닥 머리카락 (Phase J-1)

- 켜기: `SkinnedCharacter.hair` 또는 `character.drive {hair:"hair/j1_ringlets.hair.json"}`. `auto`는 `character.condition {hair:{...}}`가 함께 쓴 레시피, 빈 문자열은 끔. 예시 레시피 4종은 `samples/skyline42/hair/`.
- 컬 조절: `curl.shape`(`none`·`helix`·`wave`), `radius_m`, `turns_per_m`, `by_clump`(타래째 말기), `weight`(제 무게로 늘어짐). 길이는 머리카락을 따라 재므로 컬이 셀수록 겉보기 길이가 짧다. 컬 1회전에 점 8개가 필요하고 가닥당 점은 최대 128개다.
- 확인: `character.status`의 `hair`(가닥 수, 몸 안에 든 점 비율, 길이 오차)와 `hair_strands`·`hair_gpu_bytes`. 얼굴이 화면을 채우면 GPU가 2~11 ms 더 든다. 한계: `docs/experiments/phase_j1/IMPOSSIBLE.md`.

## 4. 파라메트릭 신체와 리타깃 (Phase J-2 / J-2b)

- 몸 만들기: `pack:body`의 `mhr_body.py make --preset tall_slim` 또는 `--height`·`--build`·`--legs`·`--waist` → `.source.json` + `.body_measurements.json`. MHR(Apache-2.0) 파생물은 커밋하지 않고 배포 시 라이선스 고지. 사용법은 `packs/body/README.md`.
- 엔진 캐릭터로: `character.condition`. 치수가 있는 소스는 `target_height_m`을 생략해야 제 키가 유지된다.
- 다른 캐릭터의 클립: `character.condition {retarget:[{source_path, clips, joint_map}]}` → `rt_<클립>`. `report.retargeted`의 발목 오차(걷기 5 mm 이하가 정상)와 발 미끄러짐을 본다. 한계: `docs/experiments/phase_j2/IMPOSSIBLE.md`.
- 큰 굽힘·관통(Phase J-2b, 모두 기본 꺼짐): `mhr_body.py make --uv --correctives` → `character.condition {twists_per_bone:3}` → `character.drive {pose_correctives:1, joint_limits:true, self_collision:true}`. 자세 보정은 한 명당 CPU 약 0.6 ms라 가까운 주인공에만 쓴다. `self_collision`은 물건을 잡는 클립에는 끈다. 한계: `docs/experiments/phase_j2b/IMPOSSIBLE.md`.

## 5. 피부·눈·얼굴 비율·의복 리핏 (Phase J-3 / J-4)

- 피부·눈: `SkinnedCharacter.skin` 또는 `character.drive {skin:"skin/j3_natural.skin.json"}`. `tone`(피부색), `eyes`(`iris`·`pupil`·`gaze_deg`), `scatter`(번짐 폭). 확인은 `character.status`의 `skin_draws`.
- 몸 치수가 바뀐 의복: `packs/garment/tools/garment_refit.py --measurements body.json` (새 체형은 `--grade`, 다른 메시는 `--base-character`). 한계: `docs/experiments/phase_j3/IMPOSSIBLE.md`.
- 표정 주름·속눈썹: `skin/j3b_expressive.skin.json`(`wrinkles{strength}`, `lashes{enabled}`). 긴 머리 근접이 느리면 `hair/j3b_long_wavy_fast.hair.json`처럼 `performance`를 켠다. 수치·한계: `docs/experiments/phase_j3b/`.
- 얼굴 비율(Phase J-4): `character.drive {face:"face/ea_youth_natural.face.json", skin:"skin/j4_youth.skin.json", hair:"hair/j4_layered_bob.hair.json"}`. 쌍꺼풀 높이는 `.face.json`의 `lids.crease_mm`과 `.skin.json`의 `portrait.crease_mm`을 같게 둔다. 눈구멍 없는 메시(MHR)에는 미적용. 보정은 `docs/experiments/phase_j4/tools/j4.py look`으로 다각도 확인. 각진 능선은 `mesh.fairing`(1 권장), 치아는 `.skin.json` `portrait.teeth`, 다발 앞머리는 `.hair.json` `style.bangs_wisps`(Phase J-4b, 모두 기본 꺼짐). 수치·한계: `docs/experiments/phase_j4/`, `docs/experiments/phase_j4b/`.

## 6. 불쾌한 골짜기 3D 머리 (오프라인 도구)

- 공포·안드로이드·인형·마네킹 전용(실사 주인공 얼굴 금지).
- 사진 없이: `python tools/uncanny_head/run.py <face_source> <work> tools/uncanny_head/example.json head <이름> [시드]` → `build` → `check` → `render`. 사진 3장 피팅은 `fit` → `build <이름> fit`.
- 동의 없는 실존 인물 사진 금지, `<face_source>`·`<work>` 커밋 금지. 상세: `docs/research/uncanny-valley-head-modeling.md`.

## 7. 얼굴·립싱크·코루틴/트랙 컷신 (F2-a)

1. `facial.status`(셰이프 수·업데이트 ms). 첫 프레임 전이면 `render.profile_frame` 1회 실행.
2. 즉석 표정: `facial.set`(`weights`·`viseme`·`emotion`/`strength`·`auto_blink_s`, `clear` 복귀, `shading:false` 비교용).
3. 립싱크: `audio.tts` → `facial.bake_lipsync`(WAV+음소 → `*.yfacial.json`, 약 10 ms/초) → `facial.play`. 오프라인 고품질 베이크는 `pack:lipsync`(`packs/lipsync/README.md`).
4. 코루틴 컷신: `coro.demo`·`coro.status`·`coro.cancel`·`coro.bench`(스크립트 `ctx.coro.wait/nextFrame/until`). 대량 개체 갱신은 ECS 사용.
5. 트랙 컷신(항목 239): `*.yun.seq.json` → `sequence.validate` → `sequence.play {paused:true, watch:true}` → `sequence.control seek` → `render.capture_aov`. 필수 이벤트만 `mandatory`, 시작은 `TriggerVolume.sequence`. 예: `samples/skyline42/sequences/terrace_standoff.yun.seq.json`.
6. 소프트 조직(D1-b) + 얼굴 모프는 모프→스키닝→소프트 델타 순(눈꺼풀·입술 핀). 측정·한계: `docs/experiments/phase_f25/LOG.md`, `docs/experiments/phase_f2a/LOG.md`.
