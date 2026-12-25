---
name: yunreal-vfx-material
description: YunReal VFX·재질 — 엔진 GPU 파티클(VfxRecipe), Effekseer 런타임(옵션)과 .efkefc → VfxRecipe 변환, 절차 재질 그래프 베이크(긁힘·얼룩·먼지·모서리 마모·녹, CPU/GPU), 노이즈 텍스처, 셰이더 효과(디졸브·스텔스·굴절·충격파·유체 배경). Use for particles, effects, dissolve, reveal, shockwave, distortion, shield, portal, Effekseer, material graphs, texture bakes and noise maps.
---

# yunreal-vfx-material — 이펙트·재질

## 언제

불꽃·연기·분수 같은 이펙트를 만들거나 옮기거나, 녹·긁힘 같은 불완전함 재질 텍스처를 구울 때.

## 절차

1. 엔진 이펙트: 장면 `VfxEffect.recipe`에 `*.yun.vfx.json`(VfxRecipe 레이어: 수명·생성 수·속도·중력·크기·색).
2. Effekseer 효과(`.efkefc`): 빌드 옵션 `YR_ENABLE_EFFEKSEER=ON`일 때만 런타임이 있다. 상태 `vfx.effekseer_status`. 많은 입자는 엔진 GPU 파티클로 옮긴다: `vfx.convert_efkefc` → VfxRecipe(옮기지 못한 필드는 레이어별 `dropped`).
3. 재질: `material.graph_bake {"graph_path":"...yrmatgraph.json","output_dir":...,"gpu":true}` → 알베도·노멀·거칠기 PNG, 미리보기 GLB, Conditioner·provenance, 타일 이음매 ΔE. 재질 파일은 `material.write`.
4. 노이즈 맵: `noise.generate`(FastNoise Lite, FBm 등).
5. 셰이더 효과(Phase I-4, 기본 꺼짐): 먼저 `fx.presets`에서 `use_for`를 읽고 브리프에 맞는 것만 고른다.
   - 물체: `surface_fx.set {"entity":"Crate","preset":"burn_away","animate_to":1,"duration_s":1.5}`. 나타날 때는 `dissolve.progress` 1에서 시작해 `animate_to` 0.
   - 화면·UI: `screen_fx.set {"preset":"scan_reveal","reveal":{"progress":0},"animate_to":1}`, 로비 배경은 `lobby_fluid`, 메뉴 등장·퇴장은 `ui_dissolve`.
   - 이벤트: `screen_fx.shockwave {"entity":"Bomb","radius":4}`, 모드 전환은 `screen_fx.transition {}` 뒤에 장면을 바꾼다.
   - 유체 점도(`viscosity`)를 바꾸면 새로 굽는다(약 1~2초, 그동안 이전 룩 없이 그려짐). 매 프레임 움직이지 말고 `speed`·색을 움직인다.
   - 발광이 하얗게 뜨면 색을 밝히지 말고 `edge_intensity`·`fluid.intensity`를 낮춘다(AgX 톤매핑).

## E4 교훈(정량)

- Effekseer 1.80 CPU 경로는 인스턴스당 약 0.6 µs(10개·8.6k 인스턴스 5.1 ms)로 많은 입자에 맞지 않는다 → 스프라이트 위주는 변환기, Effekseer는 리본·궤적 강조에만(E4 IMPOSSIBLE 1).
- 부모 노드 운동이 만드는 리본·궤적은 VfxRecipe로 옮길 수 없다(E4 IMPOSSIBLE 2).
- 샘플 이펙트·Material Maker 커뮤니티 재질은 라이선스 불확실로 금지. 효과·그래프는 자체 제작.

## 연계

- 캡처 비교: `yunreal-render-look`. 비용: `yunreal-perf`.
