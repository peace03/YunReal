---
name: yunreal-scene
description: YunReal 장면 파일(`*.yun.scene.json`)과 라이브 ECS 월드를 MCP로 읽고 고치고 저장한다 — 엔티티·컴포넌트 패치, 지면 맞춤 배치·산포, 체크포인트/롤백, 델타 저장, batch.run DAG. Use when editing scene entities, components, prefabs or saving / loading scenes.
---

# yunreal-scene — 장면 작성·편집

## 언제

엔티티 추가·삭제, 컴포넌트 값 변경, 물체를 지면에 놓기, 장면 저장·불러오기, 여러 편집을 한 번에 적용하거나 되돌릴 때.

## 절차

1. 세션: `yunreal_player --mcp --scene <path>`(헤드리스 캡처까지 가능). 장면 스키마는 `schemas/`와 `docs/architecture/03-ecs-and-scene-schema.md`.
2. 읽기: `scene.inspect`(`query`로 이름·컴포넌트 필터). 깨진 재질·텍스처·메시는 응답 `warnings`에 나온다.
3. 편집 전 `scene.checkpoint {"label": "..."}`.
4. 편집: `scene.patch`(RFC 6902, `atomic: true` 기본). 라이브 월드 경로는 `/entities/<id>/components/<Comp>/<field>`. 지면 위 배치는 `scene.place_grounded`, 다수 배치는 `scene.scatter_grounded`, 데칼은 `scene.add_decals`.
5. 확인: 다시 `scene.inspect`, 화면은 `render.capture_aov`(→ `yunreal-render-look`).
6. 저장: `scene.save {"path": ...}` 또는 변경분만 `scene.save_delta`(엔티티별 merge patch). 실패·악화 시 `scene.rollback`.
7. 여러 단계는 `batch.run`으로 묶어 조건부 실행(앞 단계 실패 시 중단).

## 컴포넌트 메모

- 물리 물체는 보통 부모(`RigidBody` + `Collider`) + 자식(`MeshRenderer`) 구조다(우프실론). 상자·구·캡슐 콜라이더는 **스케일을 무시**하므로 `half_extents`를 월드 크기로 적는다. `mesh`/`convex`는 `MeshRenderer.mesh`와 스케일을 따른다.
- `Collider` 없는 `MeshRenderer`는 레이캐스트·`level.sightline`·캐릭터 충돌에 잡히지 않는다(→ `yunreal-quality-loop`의 콜라이더 누락 검사).
- 새 컴포넌트 필드는 기본값이 기존 동작과 같아야 한다(끄면 비트 동일).

## 연계

- 결과를 점수로 판정·자동 보정: `yunreal-quality-loop`. 성능 영향: `yunreal-perf`. 지형·날씨·식생: `yunreal-world`.
