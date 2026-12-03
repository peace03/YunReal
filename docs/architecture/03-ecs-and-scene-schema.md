# 03. ECS (`Flecs`) & Canonical Scene/Prefab Schemas

## 1. Why `Flecs` in `yr_ecs`
`yr::World` wraps `flecs::world` while keeping Flecs' core strengths intact:
- **Native Hierarchies**: `(flecs::ChildOf, parent)` handles scene trees, transform propagation, and cascading entity destruction without manual vector trees.
- **Native Prefab Inheritance**: `(flecs::IsA, prefab_entity)` gives instant archetype instantiation with per-instance component overrides.
- **Built-in Reflection + JSON**: Core components (`yr::Transform`, `yr::Name`, `yr::Camera`, `yr::MeshRenderer`, `yr::DirectionalLight`, `yr::PointLight`) are registered with Flecs reflection so live worlds serialize directly to/from JSON and can be inspected via **Flecs Explorer**.
- **Query DSL**: Both C++ systems and AI diagnostic tools (`scene.inspect` filters) can query entities cleanly (e.g. `Transform, MeshRenderer, !Hidden`).

## 2. Canonical Text File Formats

### Scene (`.yun.scene.json`)
Validated against `schemas/yun.scene.schema.json`.
- `version`: format semver (`"1.0"`).
- `settings`: `fixed_dt`, `seed` (deterministic RNG), `render_graph` path, `environment` lighting.
- `entities`: flat ordered array of entity descriptors with stable string `id`, optional `parent` (`ChildOf`), optional `prefab` (`IsA`), and `components` or `overrides` map.

### Prefab (`.yun.prefab.json`)
Validated against `schemas/yun.prefab.schema.json`.
- Reusable entity/sub-hierarchy template supporting nested children and typed component defaults.

### Material (`.yun.mat.json`)
Validated against `schemas/yun.mat.schema.json`.
- References a Slang shader/material model (e.g. `"pbr_standard"`, `"pbr_clearcoat"`, `"unlit"`), scalar/vector parameters, texture slots (sRGB vs Linear explicitly marked), and pipeline flags (`alpha_mode`, `double_sided`).

## 3. Minimal-Diff AI Editing Workflow (`RFC 6902 JSON Patch`)
Instead of rewriting a 5,000-line scene file and risking accidental entity deletion, AI tools apply targeted patches:
```json
[
  { "op": "replace", "path": "/entities/1/components/Transform/position", "value": [2.0, 1.5, 0.0] },
  { "op": "replace", "path": "/entities/0/components/DirectionalLight/intensity_lux", "value": 110000.0 }
]
```
`yr_scene` validates the patched JSON against the schema (using Glaze) *before* mutating the live `yr::World`, guaranteeing atomic rollback on invalid edits.

## 4. 지형 컴포넌트 (`Terrain`, ECR-G01/G02)
- `Terrain`은 `Transform.position`을 원점으로 하는 하이트필드 지형입니다(회전 없음·단위 스케일 필수, 위반 시 렌더·콜라이더 모두 경고 후 생략). `.r16` 샘플 (x, z)는 `position + (x, 0, z)·sample_spacing_m`, 높이 `height_offset + height_scale·정규화값`에 놓입니다.
- 필드: `heightmap`/`heightmap_width`/`heightmap_height`, `sample_spacing_m`, `height_scale`, `height_offset`, `splatmaps`(RGBA8 1~2장, 레이어 0-3/4-7 가중치), `layers`(1~8개 `TerrainLayer{albedo, normal, orm, height, tiling_m}`), `cliff_layer`, `cliff_slope_threshold`, `blend_depth`, `macro_albedo`, `detail_fade_start_m`/`detail_fade_end_m`, `clipmap_cell_m`/`clipmap_levels`, `visible`, `cast_shadows`, `generate_collider`, `friction`, `layer`(쿼리 레이어 비트).
- **런타임** (`runtime_terrain.cpp`): 첫 `Terrain` 엔티티를 렌더합니다. 하이트맵을 미터로 변환해 R32F로 올리고, 레이어 텍스처는 모두 같은 정사각 해상도여야 하며(아니면 경고 후 미렌더) 빈 슬롯은 기본값(알베도 회색, 노멀 (128,128,255), ORM (255,230,0))으로 채워 밉 체인과 함께 `Texture2DArray` 3종(albedo+height(A) sRGB, normal, ORM)으로 구성합니다. GPU 자산은 엔티티·경로 시그니처가 바뀔 때만 다시 만들고, 머티리얼 스칼라는 매 프레임 반영합니다.
- **물리**: `generate_collider`이면 같은 하이트맵 로더(`detail::load_terrain_heights`)를 쓰는 `PhysicsWorld::set_heightfield_provider`로 정적 Jolt `HeightFieldShape`(user_data = 엔티티 id, `friction`, `layer`)를 자동 생성하며, `ctx.raycast`와 물리 쿼리가 렌더와 같은 표면을 봅니다. 입력이 바뀌면 재생성, 컴포넌트 제거 시 바디를 제거합니다.
