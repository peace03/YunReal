---
name: yunreal-vfx-material
stage: [art]
triggers: [vfx, 이펙트, effect, 파티클, particle, effekseer, efkefc, 불꽃, 연기, smoke, 재질 그래프, material graph, procedural material, 녹슨, rust, 긁힘, scratch, 마모, 텍스처 베이크, bake, 노이즈 텍스처, 디졸브, dissolve, 충격파, shockwave]
summary: 엔진 GPU 파티클(VfxRecipe)·Effekseer 변환·절차 재질 그래프 베이크·노이즈·셰이더 효과
references: [references/shader-fx-details.md, references/pbr-and-trims.md, references/elemental-recipes.md]
description: YunReal VFX·재질 — 엔진 GPU 파티클(VfxRecipe), Effekseer 런타임·변환, 절차 재질 그래프 베이크(긁힘·얼룩·먼지·녹), 노이즈 텍스처, 셰이더 효과(디졸브·충격파·유체). Use for particles, effects, dissolve, shockwave, Effekseer, material graphs, texture bakes and noise maps.
---

# yunreal-vfx-material — 이펙트·재질

셰이더 효과 파라미터(`surface_fx.set`, `screen_fx.set`, AgX 발광 제어)와 E4 정량 교훈은 [`references/shader-fx-details.md`](references/shader-fx-details.md)를 읽는다.
실측 PBR 수치(금속·비금속·텍스처 검수)와 트림 시트·타일링 원칙은 [`references/pbr-and-trims.md`](references/pbr-and-trims.md)를 참고한다.

불·물·얼음·번개 이펙트의 실루엣과 출발 레시피는 [`references/elemental-recipes.md`](references/elemental-recipes.md)를 읽는다.

## 언제

- 불꽃·연기·충격파 같은 이펙트를 만들거나 Effekseer 파일을 옮길 때, 또는 `art/materials/`에 녹·긁힘 같은 절차 재질 텍스처를 구울 때.

## 절차

1. **엔진 GPU 파티클**: 장면 `VfxEffect.recipe`에 `*.yun.vfx.json`(수명·생성 수·속도·중력·크기·색)을 연결한다.
2. **Effekseer(`.efkefc`)**: `YR_ENABLE_EFFEKSEER=ON`일 때 `vfx.effekseer_status` 확인. 대량 스프라이트는 `vfx.convert_efkefc`로 `VfxRecipe` 변환(미지원 필드는 `dropped` 확인).
3. **절차 재질 베이크**: `material.graph_bake {"graph_path":"...yrmatgraph.json","output_dir":...,"gpu":true}` → 알베도·노멀·거칠기 PNG, 미리보기 GLB, provenance, 타일 이음매 ΔE. 재질 파일은 `art/materials/`에 `material.write`로 저장.
4. **노이즈 맵**: `noise.generate`(FastNoise Lite, FBm 등).
5. **셰이더 효과(기본 꺼짐)**: `fx.presets`의 `use_for`를 먼저 읽고 `surface_fx.set`(물체 디졸브 등)·`screen_fx.set`(화면·UI)·`screen_fx.shockwave`·`screen_fx.transition` 중 브리프에 맞는 것만 적용.

## 금지 게이트

- 대량 입자에 Effekseer CPU 경로를 남용하지 않는다(리본·궤적 강조에만 제한).
- 유체 배경의 `viscosity`를 매 프레임 변경하지 않는다(재베이크 1~2초 스터터).
- 라이선스 불확실한 샘플 이펙트·Material Maker 커뮤니티 재질 복사 금지.

## 연계

- 캡처 비교·룩: `yunreal-render-look`. 프레임 비용: `yunreal-perf`. 장면 배치: `yunreal-scene`.
