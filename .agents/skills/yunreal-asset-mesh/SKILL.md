---
name: yunreal-asset-mesh
stage: [art]
triggers: [에셋, asset, import, 가져오기, glb, gltf, 메시, mesh, lod, 폴리곤, triangle, 압축, meshlet, conditioner, 다양체, manifold, 메시 린트, 생성 메시, trellis, game-assets, opengame-gcd, blender]
summary: 외부 에셋 가져오기·Conditioner·메시 생성·LOD·압축·다양체 린트와 무료 에셋 규칙
references: [blender_shots.py, references/asset-sources-and-blender.md, references/foliage-impostor.md, references/blender-qa-delivery.md, references/lod-budgets.md]
description: YunReal 에셋 파이프라인 — glTF/GLB 가져오기, Asset Conditioner(콜라이더 프록시·provenance), 생성 메시 변환(TRELLIS 등), 절차 메시, meshoptimizer LOD·압축·meshlet, mesh.lint 다양체 검사. Use for importing assets, generating or optimizing meshes, LODs, compression and mesh lint.
---

# yunreal-asset-mesh — 에셋·메시

외부 에셋 MCP(`game-assets`, `opengame-gcd`)·Blender headless·E1 정량 교훈 상세는 [`references/asset-sources-and-blender.md`](references/asset-sources-and-blender.md), Blender 템플릿은 [`blender_shots.py`](blender_shots.py)를 읽는다.
원경용 반팔면체 아틀라스는 [`references/foliage-impostor.md`](references/foliage-impostor.md)를 따른다.
Asset Conditioner 앞단 `tools/blender_qa/` 호출과 납품 검증 체크리스트는 [`references/blender-qa-delivery.md`](references/blender-qa-delivery.md)를 읽는다.

## 언제

- 외부 3D 모델을 `art/assets/`로 가져와 장면에 넣거나, 메시를 생성·단순화·압축하거나, 메시 결함(열린 모서리·비다양체)을 검사할 때.

## 절차

1. **가져오기**: `asset.import`(glTF/GLB, 텍스처 검사, 프리팹 생성) → `asset.apply`로 엔티티에 연결. 생성 모델(TRELLIS 등)은 `asset.convert_generated`.
2. **정리**: `asset.condition`(단위·피벗·PBR 검사, 충돌 프록시 `*.collision.glb`, provenance). 캐릭터는 `character.condition`(→ `yunreal-character-anim`).
3. **절차 메시**: `mesh.generate`.
4. **최적화**: `mesh.optimize`(정점 캐시·오버드로우·fetch, 자동 LOD `target_ratio` 또는 `max_error`, 정점·인덱스 압축). 평면 셰이딩 하드 서피스는 **ATVR ≤ 1.05**와 `max_error` 상한을 쓴다.
5. **검사**: `mesh.lint`(`output_mode:"gate"`), 형태 비교 `mesh.shape_diff`.

## 외부 에셋 요약

- **환경·소품(`game-assets` MCP)**: `project_style` → `asset_search` → `asset_preview` → `asset_place`(`art/assets/`) → `asset.import` → `asset.condition`. 기본 **CC0만** 허용(CC-BY는 소유자 승인 시 크레딧 커밋). 작업 후 `~/.game-assets/cache` 삭제.
- **리깅 캐릭터(`opengame-gcd` MCP)**: `art/assets/opengame_gcd/`(기존 프로젝트의 `assets/opengame_gcd/`도 유효)에만 저장(git 제외), 현재는 `asset.import`·`anim.import` 사용. 커밋 전 `python -P scripts/check_opengame_gcd.py <프로젝트 폴더>` 종료 코드 0 확인.
- **Blender headless**: `blender -b --factory-startup --python-exit-code 1 -P <script.py> -- --out <dir>`(상수 시드, 표 기반 PROPS·SHOTS).

## 금지 게이트

- 출처·라이선스 없는 에셋 반입, `spdx` 위조, `opengame_gcd/`의 `git add -f` 또는 재배포 금지.
- 별도 라이선스 샘플 에셋(AC03 샘플, Wicked `Content/`, Effekseer 샘플, Material Maker 커뮤니티 재질) 복사 금지.
- 상표·저작권 침해 의심 모델(실제 브랜드·유명 작품 유사 소품) 사용 금지.

## 연계

- 장면 배치: `yunreal-scene`. 캐릭터 리깅·애니메이션: `yunreal-character-anim`. 성능 영향: `yunreal-perf`. 콜라이더 누락 보정: `yunreal-quality-loop`.
- LOD 색·실루엣 검사와 GPU 비용 추정: [`references/lod-budgets.md`](references/lod-budgets.md).
