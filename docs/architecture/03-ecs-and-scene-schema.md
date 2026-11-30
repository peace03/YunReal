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
