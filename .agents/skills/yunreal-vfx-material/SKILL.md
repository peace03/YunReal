---
name: yunreal-vfx-material
description: YunReal VFX·재질 — 엔진 GPU 파티클(VfxRecipe), Effekseer 런타임(옵션)과 .efkefc → VfxRecipe 변환, 절차 재질 그래프 베이크(긁힘·얼룩·먼지·모서리 마모·녹, CPU/GPU), 노이즈 텍스처. Use for particles, effects, Effekseer, material graphs, texture bakes and noise maps.
---

# yunreal-vfx-material — 이펙트·재질

## 언제

불꽃·연기·분수 같은 이펙트를 만들거나 옮기거나, 녹·긁힘 같은 불완전함 재질 텍스처를 구울 때.

## 절차

1. 엔진 이펙트: 장면 `VfxEffect.recipe`에 `*.yun.vfx.json`(VfxRecipe 레이어: 수명·생성 수·속도·중력·크기·색).
2. Effekseer 효과(`.efkefc`): 빌드 옵션 `YR_ENABLE_EFFEKSEER=ON`일 때만 런타임이 있다. 상태 `vfx.effekseer_status`. 많은 입자는 엔진 GPU 파티클로 옮긴다: `vfx.convert_efkefc` → VfxRecipe(옮기지 못한 필드는 레이어별 `dropped`).
3. 재질: `material.graph_bake {"graph_path":"...yrmatgraph.json","output_dir":...,"gpu":true}` → 알베도·노멀·거칠기 PNG, 미리보기 GLB, Conditioner·provenance, 타일 이음매 ΔE. 재질 파일은 `material.write`.
4. 노이즈 맵: `noise.generate`(FastNoise Lite, FBm 등).

## E4 교훈(정량)

- Effekseer 1.80 CPU 경로는 인스턴스당 약 0.6 µs(10개·8.6k 인스턴스 5.1 ms)로 많은 입자에 맞지 않는다 → 스프라이트 위주는 변환기, Effekseer는 리본·궤적 강조에만(E4 IMPOSSIBLE 1).
- 부모 노드 운동이 만드는 리본·궤적은 VfxRecipe로 옮길 수 없다(E4 IMPOSSIBLE 2).
- 샘플 이펙트·Material Maker 커뮤니티 재질은 라이선스 불확실로 금지. 효과·그래프는 자체 제작.

## 연계

- 캡처 비교: `yunreal-render-look`. 비용: `yunreal-perf`.
