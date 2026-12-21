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

## E1 교훈(정량)

- 평면 셰이딩 하드 서피스 메시는 ACMR ≤ 0.75가 수학적으로 불가능하다(정점/삼각형 하한 1.15~1.94). **ATVR ≤ 1.05**로 판정한다.
- 저폴리 하드 서피스 LOD는 비율 모드가 형태를 무너뜨린다 → `max_error`(예: 1%) 상한 모드를 쓰고, 줄지 않는 메시는 임포스터·컬링 거리로 다룬다.
- 작은 에셋(≈13 KB)은 디코드 처리량보다 고정 비용이 지배한다. 로드 시간으로 판정한다.

## 라이선스

- 에셋 출처·라이선스는 provenance에 남긴다. 별도 라이선스 샘플 에셋(AC03 샘플, Wicked `Content/`, Effekseer 샘플, Material Maker 커뮤니티 재질)은 복사 금지.

## 연계

- 장면 배치: `yunreal-scene`. 성능 영향: `yunreal-perf`. 콜라이더 누락 자동 보정: `yunreal-quality-loop`.
