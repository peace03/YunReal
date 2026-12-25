---
name: yunreal-asset-mesh
description: YunReal 에셋 파이프라인 — glTF/GLB 가져오기, Asset Conditioner(콜라이더 프록시·provenance), 생성 메시 변환(TRELLIS 등), 절차 메시, meshoptimizer LOD·압축·meshlet, mesh.lint 다양체 검사, 형태 차이. Use for importing assets, generating or optimizing meshes, LODs, compression and mesh lint.
---

# yunreal-asset-mesh — 에셋·메시

## 언제

외부 모델을 장면에 넣거나, 메시를 생성·단순화·압축하거나, 메시 결함(열린 모서리·비다양체)을 검사할 때.

## 절차

1. 가져오기: `asset.import`(glTF/GLB, 텍스처 검사, 프리팹 생성) → `asset.apply`로 엔티티에 연결. 생성 모델(TRELLIS 등)은 `asset.convert_generated`.
2. 정리: `asset.condition`(Asset Conditioner: 단위·피벗·PBR 검사, 충돌 프록시 `*.collision.glb`, provenance). 캐릭터는 `character.condition`(→ `yunreal-character-anim`).
3. 절차 메시: `mesh.generate`.
4. 최적화: `mesh.optimize`(정점 캐시·오버드로우·fetch, 자동 LOD `target_ratio` 또는 오차 상한 `max_error`, 정점·인덱스 코덱 압축·양자화).
5. 검사: `mesh.lint`(`output_mode:"gate"`), 형태 비교 `mesh.shape_diff`.

## 무료 에셋: game-assets MCP

저장소와 새 프로젝트의 `.mcp.json`에 `uvx game-assets==0.65.0`(MIT, 버전 고정)이 있습니다. `uv`가 없으면 이 서버만 연결에 실패하고 `yunreal` 서버는 그대로입니다. 버전은 소유자 승인 없이 올리지 않습니다.

흐름: **game-assets 검색·다운로드 → YunReal Asset Conditioner → YunReal MCP 배치**

1. `project_style` → `asset_search` → `asset_preview`(눈으로 확인) → `asset_place`(게임 프로젝트 폴더의 `assets/`). 룩은 실사(realistic)를 권장합니다. 3D는 GLB/glTF를 고릅니다.
2. `asset.import` → `asset.condition` → `asset.apply`, 배치는 `yunreal-scene`.
3. 라이선스: **기본은 CC0만**. CC-BY는 소유자가 승인한 때에만 `project_style(credit=true)`를 켭니다. `game-assets.json`·`ASSET_CREDITS.md`를 커밋하고 게임 크레딧 화면에 그 문구를 넣습니다(Conditioner가 고친 파일은 "수정함" 표기). 변환본을 쓰는 동안 원본을 `asset_remove` 하지 않습니다(크레딧 줄이 함께 빠집니다).
4. Sketchfab·Objaverse·SimReady·ABO 결과는 라이선스와 별개로 **상표·저작권을 눈으로 확인**합니다(실제 브랜드 로고·포장, 알려진 게임·영화를 닮은 캐릭터·소품). 의심되면 쓰지 않습니다.
5. 작업이 끝나면 캐시 `~/.game-assets/cache`(`GAME_ASSETS_HOME`을 바꿨다면 그 아래 `cache`)를 지웁니다. 상위 폴더는 지우지 않습니다.

## E1 교훈(정량)

- 평면 셰이딩 하드 서피스 메시는 ACMR ≤ 0.75가 수학적으로 불가능하다(정점/삼각형 하한 1.15~1.94). **ATVR ≤ 1.05**로 판정한다.
- 저폴리 하드 서피스 LOD는 비율 모드가 형태를 무너뜨린다 → `max_error`(예: 1%) 상한 모드를 쓰고, 줄지 않는 메시는 임포스터·컬링 거리로 다룬다.
- 작은 에셋(≈13 KB)은 디코드 처리량보다 고정 비용이 지배한다. 로드 시간으로 판정한다.

## 라이선스

- 에셋 출처·라이선스는 provenance에 남긴다. 별도 라이선스 샘플 에셋(AC03 샘플, Wicked `Content/`, Effekseer 샘플, Material Maker 커뮤니티 재질)은 복사 금지.

## 연계

- 장면 배치: `yunreal-scene`. 성능 영향: `yunreal-perf`. 콜라이더 누락 자동 보정: `yunreal-quality-loop`.
