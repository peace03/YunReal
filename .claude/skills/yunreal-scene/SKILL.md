---
name: yunreal-scene
description: YunReal 장면 파일(`*.yun.scene.json`)과 라이브 ECS 월드를 MCP로 읽고 고치고 저장한다 — 엔티티·컴포넌트 패치, 지면 맞춤 배치·산포, 체크포인트/롤백, 델타 저장, batch.run DAG, 카메라 연출 문법(180도 법칙·3분할·헤드룸/리드룸·J/L컷, 렌즈·포커스 풀). Use when editing scene entities, components, prefabs, saving / loading scenes, or staging camera shots and cutscenes.
---

# yunreal-scene — 장면 작성·편집

## 언제

엔티티 추가·삭제, 컴포넌트 값 변경, 물체를 지면에 놓기, 장면 저장·불러오기, 여러 편집을 한 번에 적용하거나 되돌릴 때.

## 절차

1. 세션: `yunreal_player --mcp --scene <path>`(헤드리스 캡처까지 가능). 장면 스키마는 `schemas/`와 `docs/architecture/03-ecs-and-scene-schema.md`.
2. 읽기: `scene.inspect`(`query`로 이름·컴포넌트 필터). 깨진 재질·텍스처·메시는 응답 `warnings`에 나온다.
3. 편집 전 `scene.checkpoint {"label": "..."}`.
4. 편집: `scene.patch`(RFC 6902, `atomic: true` 기본). 라이브 월드 경로는 `/entities/<n>/components/<Comp>/<field>`(`n`은 장면 문서의 엔티티 순번; `{"op":"test","path":"/entities/<n>/id"}`를 앞에 두면 잘못 짚지 않는다). 지면 위 배치는 `scene.place_grounded`, 다수 배치는 `scene.scatter_grounded`, 데칼은 `scene.add_decals`.
5. 확인: 배치 후 `scene_spatial_query {"target":"<id>","camera":"<카메라>"}`로 뜸·관통·가림을 검증(AABB·표본 레이 근사). 다시 `scene.inspect`, 화면은 `render.capture_aov`(→ `yunreal-render-look`).
6. 저장: `scene.save {"path": ...}` 또는 변경분만 `scene.save_delta`(엔티티별 merge patch). 실패·악화 시 `scene.rollback`.
7. 여러 단계는 `batch.run`으로 묶어 조건부 실행(앞 단계 실패 시 중단).

## 그레이박스 선고정 (실사 장면)

디테일·에셋을 놓기 **전에** 회색 박스만으로 화면을 확정합니다. 에셋을 놓은 뒤에 카메라를 옮기면 배치와 조명을 다시 해야 합니다.

1. 주요 덩어리를 `procedural://cube`와 무채색 재질(알베도 0.5, 러프니스 0.8)로 세웁니다. 크기는 실제 미터 단위입니다.
2. 고정합니다: 카메라 위치·방향, 렌즈(화각), 태양 고도·방위(`DirectionalLight`), 화면의 실루엣·지평선.
3. `render.capture_aov`로 검증합니다(구도·그림자 방향·실루엣이 읽히는가). 통과하면 `scene.checkpoint {"label":"greybox_locked"}`, 그다음에 에셋으로 교체합니다. 교체 중 카메라·태양은 바꾸지 않습니다.

## 반복 메시의 복제 티 없애기

창문·판자·기둥·소품처럼 같은 메시·재질을 여러 번 놓은 곳은 재질에 `per_instance_variation`(0~1, 기본 0 = 꺼짐)을 줍니다: `material.write {"material_path":"...","per_instance_variation":0.5}`. 배치마다 알베도 색조(강도 1에서 약 ±14°)·명도(±25%)와 러프니스(±0.2)가 조금씩 달라집니다. 값은 엔티티 ID에서 나오므로 LOD 전환·스트리밍에도 유지됩니다. 0.3~0.6이 자연스럽습니다. 불투명 G-버퍼 메시에만 적용됩니다(투명 유리·식생 산포·VAT 군중·RT 반사 히트는 그대로).

## 컴포넌트 메모

- 물리 물체는 보통 부모(`RigidBody` + `Collider`) + 자식(`MeshRenderer`) 구조다(우프실론). 상자·구·캡슐 콜라이더는 **스케일을 무시**하므로 `half_extents`를 월드 크기로 적는다. `mesh`/`convex`는 `MeshRenderer.mesh`와 스케일을 따른다.
- `Collider` 없는 `MeshRenderer`는 레이캐스트·`level.sightline`·캐릭터 충돌에 잡히지 않는다(→ `yunreal-quality-loop`의 콜라이더 누락 검사).
- 새 컴포넌트 필드는 기본값이 기존 동작과 같아야 한다(끄면 비트 동일).

## 카메라 연출(Phase K)

숏을 놓거나 `*.yun.seq.json`의 `camera`를 쓰기 전에 아래를 정한다. 어기려면 이유(불안·단절)가 있어야 한다.

1. **180도 법칙**: 두 인물(또는 인물과 시선 대상)을 잇는 선을 긋고, 한 장면의 모든 카메라를 그 선의 **한쪽**에 둔다. 검산: 선의 방향 `a`(A→B)와 카메라 방향 `c`(A→카메라)의 `a.x*c.z - a.z*c.x` 부호가 모든 숏에서 같다. 넘어가야 하면 선 위의 중립 숏이나 화면 안에서 넘는 이동 숏을 끼운다. `CameraDirector`의 `dialogue` 숏은 대화 중 한쪽을 스스로 지킨다.
2. **3분할**: 주인공의 눈을 위쪽 1/3 선에, 몸을 좌우 1/3 선에 둔다. 거리 `d`에서 1/3 선까지의 폭은 `d * tan(가로 화각/2) / 3`이고, 시퀀서에서는 이만큼 `look_offset`을 옮긴다(가로·세로 화각은 `camera.optics` 응답).
3. **헤드룸·리드룸**: 머리 위 여백은 화면 높이의 5~10%(클로즈업은 이마가 잘려도 된다). 보는 쪽·움직이는 쪽 여백을 등 뒤보다 넓게, 대략 2:1로 둔다. 이동 캐릭터는 `CameraDirector.lookahead_s` 0.3~0.5가 이 여백을 만든다.
4. **숏 크기와 렌즈**(풀프레임): 24 mm 공간 소개, 35 mm 걷기·전신, 50 mm 상반신, 85 mm 얼굴, 135 mm 압축된 감시 시점. 같은 인물로 이어 붙이는 숏은 각도 30도 이상 또는 크기 두 단계 이상 달라야 튀지 않는다.
5. **J컷·L컷**: 대사와 화면을 같은 순간에 자르지 않는다. J컷은 다음 화자의 대사의 `start_s`를 화면 전환보다 0.3~0.8초 앞에, L컷은 앞 화자의 대사의 `end_s`를 전환보다 0.3~0.8초 뒤에 둔다(`camera`와 `dialogue` 트랙은 시각이 독립이다). 장면이 바뀔 때는 `audio` 트랙의 환경음도 같은 방식으로 먼저 넣는다.
6. **움직임**: 기본은 고정. 이유가 있을 때만 `move`를 `handheld`(1~3 Hz, 긴장)·`steadicam`(따라 걷기)·`crane`(공간 드러내기)으로 바꾼다. 기울임(`roll_deg`·`dutch_deg`)은 2~8도, 한 장면에 한 번.

```json
{"name":"B 얼굴","start_s":3.0,"end_s":6.0,"look_at":"B","look_offset":[0.12,1.55,0],"move":"handheld","move_strength":0.5,
 "keys":[{"t":0,"position":[1.2,1.6,1.4],"focal_mm":85,"f_stop":2.0,"focus_m":4.0},{"t":0.8,"position":[1.2,1.6,1.4],"focal_mm":85,"f_stop":2.0,"focus_m":1.9}]}
```

게임 중 카메라: 렌즈는 `camera.optics {"focal_mm":50,"f_stop":2.8,"focus_entity":"Hero","focus_pull_s":0.8}`, 흔들림·헤드밥·대시 화각은 `camera.rig`, 타격은 `camera.impulse {"trauma":0.5,"from":[x,y,z]}`. 추적 구도(횡스크롤 `side`, 레일 `dolly`, `dead_zone`/`soft_zone`, 벽 근접 페이드 `fade_start_m`)는 `CameraDirector` 컴포넌트를 `scene.patch`로 고친다. `camera.comfort`는 플레이어의 멀미 방지 설정이므로 연출용으로 쓰지 않는다. 컷신이 끝난 뒤 카메라가 움직이는 중이면 시퀀스에 `"blend_out":"inertialize"`를 준다.

확인: `sequence.validate` → `sequence.control`로 숏마다 처음·가운데·끝을 캡처 → 위 1~5를 화면에서 다시 본다.

## 연계

- 결과를 점수로 판정·자동 보정: `yunreal-quality-loop`. 성능 영향: `yunreal-perf`. 지형·날씨·식생: `yunreal-world`.
