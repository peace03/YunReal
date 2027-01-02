---
name: yunreal-scene
stage: [dev]
triggers: [장면, scene, 엔티티, entity, 컴포넌트, component, 배치, place, 패치, patch, 저장, save, 로드, load, 체크포인트, checkpoint, 롤백, rollback, 프리팹, prefab, json]
summary: 장면 파일·엔티티·컴포넌트 MCP 편집·지면 배치·체크포인트·카메라 연출·간접 통제
references: [references/staging-and-indirect-control.md, references/depth-composition-6.md, references/interior-realism.md]
description: YunReal 장면 파일(`*.yun.scene.json`)과 라이브 ECS 월드를 MCP로 읽고 고치고 저장한다 — 엔티티·컴포넌트 패치, 지면 배치·산포, 체크포인트/롤백, 델타 저장, batch.run DAG, 카메라 연출과 간접 통제. Use when editing scene entities, components, prefabs, saving/loading scenes, or staging camera shots.
---

# yunreal-scene — 장면 작성·편집

간접 통제 6법·공간 전환점·복제 티 제거·카메라 연출 문법(Phase K) 상세는 [`references/staging-and-indirect-control.md`](references/staging-and-indirect-control.md)를 읽는다.

카메라 이동과 전경·중경·원경 배치를 검수할 때는 [장면의 깊이감 체크리스트](references/depth-composition-6.md)를 사용한다.

실사 실내를 만들거나 다듬을 때는 [`references/interior-realism.md`](references/interior-realism.md)를 읽는다.

## 언제

- `scenes/*.yun.scene.json`의 엔티티 추가·삭제, 컴포넌트 편집, 지면 배치, 저장·롤백, 카메라 숏·공간 연출을 구성할 때.

## 절차

1. **세션·읽기**: `yunreal_player --mcp --scene <path>`(스키마 `docs/architecture/03-ecs-and-scene-schema.md`) → `scene.inspect`(`warnings` 확인).
2. **체크포인트**: 편집 전 반드시 `scene.checkpoint {"label": "..."}`.
3. **편집·배치**: `scene.patch`(RFC 6902, `atomic: true`, 앞단에 `{"op":"test","path":"/entities/<n>/id"}` 권장). 지면 배치는 `scene.place_grounded`·`scene.scatter_grounded`, 데칼은 `scene.add_decals`. 복제 티는 `material.write`(`art/materials/`)에 `per_instance_variation`(0.3~0.6).
4. **공간 검증**: `scene_spatial_query {"target":"<id>","camera":"<카메라>"}`로 뜸·관통·가림 확인 → `scene.inspect` → `render.capture_aov`.
5. **저장·복구**: `scene.save` 또는 `scene.save_delta`. 실패·악화 시 `scene.rollback`. 다단계는 `batch.run`.

## 그레이박스 선고정·간접 통제 (《The Art of Game Design》 원리 반영)

- **그레이박스 선고정**: `procedural://cube`와 무채색 재질(알베도 0.5, 러프니스 0.8)로 카메라·렌즈·태양·실루엣을 먼저 확정(`scene.checkpoint {"label":"greybox_locked"}`)한 뒤 에셋 교체.
- **간접 통제 6법**: 화살표 UI 대신 ① 공간 제약 ② 랜드마크 ③ 다이제틱 UI ④ 명암·색·빛줄기 ⑤ 캐릭터 시선·동선 ⑥ 공간 음향으로 유도.
- **공간 리듬·60fps 초점**: 압박(좁은 복도)→개방(넓은 공간)과 진입 전환점을 배치하고, 시선 초점에 조명·디테일·음향을 집중해 60fps(15 ms) 균형을 맞춘다.

## 컴포넌트 주의·금지 게이트

- 상자·구·캡슐 `Collider`는 **스케일을 무시**하므로 `half_extents`를 월드 크기로 적는다(`mesh`/`convex`는 스케일 추종). `Collider` 없는 `MeshRenderer`는 레이캐스트·시야선·충돌에서 누락된다.
- 새 컴포넌트 필드는 기본값이 기존 동작과 동일해야 한다(끄면 0픽셀). `camera.comfort`를 연출용으로 쓰지 않는다.

## 연계

- 품질 게이트·자동 보정: `yunreal-quality-loop`. 룩·캡처: `yunreal-render-look`. 성능: `yunreal-perf`. 지형·날씨·식생·AI: `yunreal-world`.
