# 원소 VFX·재질 레시피 (불·물·얼음·번개)

원본: `MengTo/Skills` (커밋 `e822e1e0`, MIT). `build-elemental-spells`, `fire-smoke-`·`water-crystal-`·`ice-frost-`·`lightning-energy-skill-vfx`의 **원리**만 옮겼습니다. Three.js 셰이더·수치·텍스처는 가져오지 않았습니다.

**원본에는 흙(대지)·바람 원소 스킬이 없습니다.** 지어내지 않고 여기에도 두지 않습니다.

## 1. 공통: 한 번의 시전

- 시전 ID·발사 표식·사거리·수명을 두고, 조준은 시선, 충돌 검사는 실제 발사 원점에서 이전→다음 위치를 훑습니다. 벽에 맞으면 거기서 끝납니다.
- **접촉 이벤트 하나**(대상·위치·법선·시뮬 시각)를 피해·표면 반응·소리·VFX가 함께 씁니다.
- 충전 → 발사 → 비행 → 접촉 → 소멸. 수명이 끝나면 빛·데칼·파티클을 돌려놓습니다.
- 원소는 색이 아니라 **실루엣**으로 구분합니다. HUD 글자 없이 읽혀야 합니다.

| 원소 | 날아가는 것 | 맞은 자리 | 흔한 실패 |
| :--- | :--- | :--- | :--- |
| 불 | 작고 뜨거운 핵 + 찢긴 주황 껍질, 늦게 따라오는 불씨 | 먼저 표면에 납작해졌다가 위로 오름, 연기 | 스크롤 텍스처(천처럼 미끄러짐), 가산 연기(회색 안개) |
| 물 | 색 없는 덩어리: 은색 테두리·어두운 반대편·날카로운 하이라이트 | 튀는 방울, 젖은 얼룩 | 청록 발광 채움(네온 관) |
| 얼음 | 속도 축에 정렬한 좁은 파편, 푸른 심 | 바깥으로 쪼개짐, 서리가 표면을 덮음 | 같은 간격의 가시(빗살), 청록 발광(아크릴) |
| 번개 | 접점 사이 가는 흰 심 + 푸른 코로나, 짧은 곁가지 | 도달 순서대로 번쩍, 다음 방전까지 눈이 쉼 | 같은 굵기 가지, 매 프레임 재생성·스트로브 |

## 2. `VfxRecipe` 출발 값 (`*.yun.vfx.json`)

값은 YunReal용 **미검증 출발점**입니다. 스키마는 `schemas/yun.vfx.schema.json`, 확인은 `yunreal_cli vfx-review`와 캡처입니다.

```json
{"version":"0","name":"elem_fire","layers":[
 {"name":"core","motif":"sustained","count":200,"lifetime_sec":0.6,"blend":"additive","intensity":3.0,"size":[0.18,0.04],
  "color_start":[3.0,1.2,0.25,0.9],"color_end":[1.0,0.1,0.01,0.0],
  "emitter":{"shape":"disc","radius":0.12,"speed":[0.6,1.2]},"forces":{"gravity":[0,2.0,0],"noise":{"strength":0.6,"frequency":2.5},"drag":2.0}},
 {"name":"smoke","motif":"smoke","count":60,"lifetime_sec":2.5,"blend":"alpha","mask":"puff","lit":1.0,"size":[0.15,0.7],
  "color_start":[0.03,0.028,0.025,0.6],"color_end":[0.02,0.02,0.02,0.0]},
 {"name":"embers","motif":"embers","count":80,"mask":"spark"}]}
```

```json
{"version":"0","name":"elem_water_splash","layers":[
 {"name":"drops","motif":"spray","count":180,"lifetime_sec":0.8,"emission":"burst","blend":"alpha","mask":"disc","lit":1.0,"size":[0.04,0.02],
  "color_start":[0.75,0.82,0.9,0.7],"color_end":[0.75,0.82,0.9,0.0],"orient":"velocity","stretch":0.03,
  "emitter":{"spread":0.8,"speed":[1.5,3.5]},"forces":{"gravity":[0,-9.8,0],"ground":{"response":"die","height":0.0}}}]}
```

```json
{"version":"0","name":"elem_ice_burst","layers":[
 {"name":"shards","motif":"impact","count":60,"lifetime_sec":0.9,"emission":"burst","blend":"alpha","mask":"spark","lit":0.6,"emissive":0.4,"size":[0.08,0.03],
  "orient":"velocity","aspect":3.0,"color_start":[0.6,0.75,1.0,0.95],"color_end":[0.35,0.5,0.9,0.0],
  "emitter":{"spread":1.0,"speed":[1.0,3.0]},"forces":{"gravity":[0,-9.8,0],"ground":{"response":"bounce","height":0.0,"bounce":0.2}}},
 {"name":"cold_mist","motif":"ambient","count":40,"mask":"puff","lit":1.0,"color_start":[0.5,0.6,0.75,0.25],"color_end":[0.5,0.6,0.75,0.0]}]}
```

```json
{"version":"0","name":"elem_lightning_impact","layers":[
 {"name":"flash","motif":"impact","count":12,"lifetime_sec":0.12,"emission":"burst","blend":"additive","intensity":4.0,"size":[0.5,0.1],
  "color_start":[1.5,1.7,3.0,0.9],"color_end":[0.15,0.18,1.0,0.0]},
 {"name":"arcs","renderer":"ribbon","count":14,"lifetime_sec":0.25,"emission":"burst","ribbon_points":24,"blend":"additive","size":[0.015,0.002],
  "color_start":[1.2,1.4,3.0,1.0],"color_end":[0.1,0.15,1.0,0.0],
  "emitter":{"spread":1.0,"speed":[3.0,7.0]},"forces":{"noise":{"strength":8.0,"frequency":6.0},"drag":6.0}}]}
```

## 3. 재질·표면 반응

| 원소 | `surface_fx` / `screen_fx` | 재질·데칼 |
| :--- | :--- | :--- |
| 불 | `burn_away`, `heat_haze`(`distortion`의 `rect` 값으로 좁힘) | 그을음 `Decal`(어두운 `grime`) |
| 물 | `underwater`(카메라가 잠길 때만) | `water_stain` 데칼, 젖은 곳 러프니스 낮춤 |
| 얼음 | `frost_shatter`(`dissolve`의 `origin` 지정) | 서리 재질을 `material.graph_bake`로 굽기 |
| 번개 | `screen_fx.shockwave` | 짧은 `PointLight` 번쩍 |

## 4. 엔진에 없는 것 (흉내 내지 말 것)

- 가지를 치는 번개 나무: `ribbon`은 입자 궤적이지 분기 트리가 아닙니다. 위 레시피는 근사입니다.
- 파티클 굴절, 레이 마치 불꽃·안개, 파티클 메시(얼음 결정)·서리 성장 시뮬레이션, 파티클 자체의 광원 방출은 `VfxRecipe`에 없습니다. 빛은 `PointLight`를 따로 둡니다.

## 5. 검수

낮·밤 두 배경에서 같은 시드로 비교하고, 가까운 벽·빗나감·엄폐물 양쪽 두 적을 시험합니다. 번쩍임은 초당 3회를 넘기지 않고, 감속 모드에서는 곁가지·불씨·흔들림을 빼되 주 궤적과 접촉 신호는 남깁니다.
