# YunReal VFX 레시피 카탈로그 (LLM용)

AI가 VFX 레시피(`*.yun.vfx.json`)를 쓸 때 읽는 요약입니다. 전체 스키마는 `schemas/yun.vfx.schema.json`에 있습니다.
여기 나오는 예시 JSON은 테스트(`[vfx][catalog]`)가 그대로 파싱하므로 항상 유효합니다.

## 1. 작업 순서

1. 모티프로 레이어를 고르고, 바꿀 값만 덮어씁니다.
2. `yunreal_cli vfx-lint <recipe>`를 실행합니다. 종료 코드 0은 오류 없음(경고는 허용), 2는 오류, 1은 사용법·파일 오류입니다. 각 항목의 `fix`대로 고칩니다.
3. `yunreal_cli vfx-review <recipe> --out <dir> --p2 [--style realistic|toon] [--camera review|topdown|fps]`를 실행합니다. 종료 코드 2는 게이트 실패이며, `gates[].hint`가 고칠 방법입니다.
4. 사람의 피드백은 저수준 값보다 먼저 조절값(`knobs`)으로 옮깁니다. 예: "더 꽉 차게" → `density 1.3`, "멀리서 안 보여" → `readability +0.3`.

## 2. 레시피 뼈대

```json
{ "version": "0", "name": "my_effect",
  "bounds": { "min": [-1.5, 0, -1.5], "max": [1.5, 3, 1.5] },
  "layers": [ { "name": "core", "motif": "sustained" } ] }
```

- 최상위 키: `name`, `seed`, `prewarm_sec`(정지 컷 시점), `duration_sec`(GIF 길이), `bounds`(리뷰 카메라가 맞추는 상자), `knobs`, `style`, `camera`, `budget{low,medium,high}`, `readability{min_far_coverage,min_far_contrast}`, `sort`, `sort_priority`, `resolution`, `layers[]`(최대 16개)
- `resolution`: `full`(기본) | `half`. 메인 렌더러 전용입니다. `half`로 두면 효과를 반해상도 오프스크린에 그린 뒤, 깊이를 보고 업샘플해 합성합니다(가장자리 헤일로 없음). 픽셀 비용이 약 1/4로 줄어 겹침이 많은 연기·먼지·안개에 씁니다. 다만 `half` 효과는 전해상도 효과와 반투명 물체보다 먼저(뒤에) 합성됩니다. 날카로운 불꽃·불티는 `full`로 둡니다.
- 레이어 = 이미터 + 힘 + 렌더러 + 재질
  - `renderer`: `sprite` | `ribbon`(궤적 띠, `ribbon_points`개 점)
  - `emitter{shape: point|sphere|disc|ring, position, radius, direction, spread 0..2, speed[min,max]}`
  - `forces{gravity, drag, vortex{origin, axis, tangential, radial, lift, core_radius}, noise{strength, frequency}}`
  - 재질: `size[start,end]`, `color_start`/`color_end`(선형 RGBA, 알파 0..1), `intensity`(HDR, 블룸), `blend: alpha|additive`, `fade_in`, `lit`(0..1 조명), `emissive`, `soft`(m)
  - `emission`: `continuous`(초당 count/lifetime) | `burst`(전부 한꺼번에, lifetime마다 반복)
  - `lods`: 이 레이어를 그리는 줌 단계(`near`, `combat`, `far`). 최소 줌 실루엣은 `["far"]`, 미세 입자는 `["near","combat"]`
  - `min_tier`: 이 확장성 단계보다 낮으면 빠짐(`low|medium|high`)

## 3. 모티프 (`layers[].motif`)

레이어가 모티프 프리셋 위에 깊은 병합됩니다. 레이어에 직접 쓴 키가 이깁니다. 프리셋에 `renderer`·`count`·`lifetime_sec`이 들어 있으므로 `name`과 `motif`만 써도 됩니다.

| 모티프 | 행동 | 프리셋 핵심값 |
|---|---|---|
| `burst` | 한 점에서 사방으로 한 번에 터짐(폭발·불꽃) | burst, sphere, spread 2, 가산 주황, 400개, 1.2초 |
| `sustained` | 계속 솟는 기둥(불꽃·오라·분수) | disc, lift 1.4, 노이즈, 가산 주황, 600개 |
| `trail` | 소용돌이를 따라가는 리본 줄기(검기·바람 줄기) | ribbon 24개 × 24점, vortex, 가산 하늘색 |
| `field` | 축 둘레를 도는 입자 장(소용돌이·자기장·흡입) | ring, vortex(tangential 4, lift 1.4), 1200개 |
| `ambient` | 넓은 영역에 떠도는 입자(먼지·반딧불·눈) | disc 반경 2.5, 느린 상승, 300개, 4초 |
| `impact` | 표면에서 위로 튀고 떨어짐(착탄·충돌) | burst, disc, 위쪽 spread 0.9, 중력 -9.8 |
| `rain` | 높이 7 m 원판에서 떨어지는 빗줄기, 땅에서 소멸 | 2400개, velocity·spark, ground die |
| `smoke` | 천천히 오르며 커지는 연기(모닥불·굴뚝) | puff, lit 0.7, 알파 회색 |
| `embers` | 솟구쳐 흔들리는 불씨·불티 | velocity·spark, HDR 주황 가산 |
| `spray` | 포물선으로 튀었다 떨어지는 물방울(물보라·파도) | 중력, ground die, lit 0.6 |

- `burst`·`impact`는 `prewarm_sec`을 lifetime의 1/4 정도로 두어야 정지 컷에 잡힙니다(린터가 경고합니다).
- **아직 없는 모티프**: `screen`(화면 왜곡·흔들림), `decal`·`dissolve`(표면 효과). 지금 렌더러에는 화면 효과·데칼 패스가 없습니다. 쓰면 오류가 나며, 렌더러 플러그인(P6)이 필요합니다.

### 환경 표현 필드 (P4, 스프라이트 전용)

- 색은 배열 대신 `"#rrggbb"`, `"#rrggbbaa"`(sRGB), 팔레트 이름 `"$name"`도 됩니다. `@알파`로 알파만 바꿉니다: `"$smoke@0"`
- 최상위 `palette{이름: "#hex" | [선형 RGBA]}`에 색을 모아 두면 색 수정이 한 줄입니다(이름은 a-z, 0-9, _)
- `orient: velocity` + `stretch`(초): 긴 축이 운동 방향, 길이 += 속력 × stretch. `aspect` = 길이 / 폭
- `mask`: `soft`(기본) | `disc` | `spark`(가는 심) | `ring` | `puff`(노이즈 연기)
- `forces.ground{response: die|bounce, height, bounce, friction}`: 지면을 위에서 뚫으면 숨김(수명 끝까지) 또는 튕김
- 체크: 주·부·세부 레이어 3단(예: 빗줄기 + 옅은 줄기 + 땅 튐), 비·물방울은 공중에서 사라지지 않게 ground, 연기는 알파·lit, 불은 가산·HDR
- `flipbook{source, fps, motion_vectors, resolution, random_start}`(스프라이트 전용, 메인 렌더러만): 엔진이 2D 유체 시뮬레이션(Stable Fluids)으로 처음 한 번 구운 64프레임 반복 아틀라스를 카드 한 장에 재생합니다. `source`는 `fire`(R = 열, 색을 짙은 주황→흰빛으로) 또는 `smoke`(R = 자체 그림자), G가 불투명도입니다. `motion_vectors`(기본 켬)는 이웃 프레임을 굽힌 흐름 방향으로 섞어 낮은 fps에서도 끊기지 않습니다. 입자 수백 개 대신 카드 2~4장이면 같은 크기 불이 되고, `vfx-review` 스틸은 플립북 대신 `mask`를 그립니다(린터 경고). 예: `samples` 대신 [`torch_fire_flipbook`](../experiments/cheap_fake_rendering/scenes/vfx/torch_fire_flipbook.yun.vfx.json)

```json
{ "version": "0", "name": "drizzle", "prewarm_sec": 1,
  "bounds": { "min": [-4.5, 0, -4.5], "max": [4.5, 7.5, 4.5] },
  "palette": { "drop": "#9fb4cf" },
  "layers": [ { "name": "drops", "motif": "rain", "count": 1200, "color_start": "$drop@0.5", "color_end": "$drop@0.5" } ] }
```

## 4. 공통 조절값 (`knobs`)

레시피 전체(`knobs`)와 레이어별(`layers[].knobs`)에 둘 수 있습니다. 둘은 곱해지고, `hue`와 `readability`는 더해집니다. 기본값이면 결과가 비트 단위로 같습니다.

| 조절값 | 기본 | 묶인 저수준 값 |
|---|---|---|
| `intensity` | 1 | intensity, emissive (밝기·블룸) |
| `scale` | 1 | 이미터 위치·반경·속도, size, 중력, vortex 전체, noise, soft. 레시피 단계는 bounds도 |
| `speed` | 1 | 속도·vortex·noise ×k, 중력 ×k², drag ×k, lifetime ÷k (같은 모양, 빠른 재생) |
| `density` | 1 | count |
| `lifetime` | 1 | lifetime과 count (방출률 유지, 긴 꼬리) |
| `color` | `{hue:0, saturation:1}` | color_start·color_end의 색상 회전(도)과 채도 |
| `readability` | 0 | 0..1. far LOD 레이어의 size·count ×(1+r), 알파를 1 쪽으로 r/2만큼 |

## 5. 스타일 프로필 (`style`, `--style`)

- `realistic`(기본): 변경 없음. 부드러운 원형 감쇠, 조명, 블룸
- `toon`: 모든 레이어 `bands 3`(스프라이트 가장자리와 조명이 3단계로 끊김), 채도 ×1.3, 가산 레이어 intensity ×0.75, emissive ×0.5
- 외곽선과 플립북 프레임레이트 계단(툰 스타일의 프레임 건너뛰기)은 아직 없습니다. 플립북 자체는 위 `flipbook` 필드로 씁니다.

## 6. 카메라 프로필 (`camera`, `--camera`)

| 프로필 | 줌(거리 배율, 피치) near / combat / far | 게이트 |
|---|---|---|
| `review` | 1× -15°, 2× -30°, 4× -50° | far 점유 ≥ 레시피 값(기본 0.5%), 대비 ≥ 0.06 |
| `topdown` | 1× -50°, 2× -60°, 3× -70° | far 점유 ≥ 2%, 대비 ≥ 0.06 |
| `fps` | 1× -5°, 2× -8°, 4× -10° | far 점유 ≥ 0.5%, 대비 ≥ 0.06, near 화면 가림 ≤ 30% |

레시피의 `readability` 값이 프로필 값보다 엄격하면 레시피 값이 쓰입니다.

## 7. 게이트·린터 실패 → 고치는 법

| 신호 | 고치는 법 |
|---|---|
| `far_coverage` 실패 | `knobs.readability` +0.3, 또는 `lods:["far"]` 실루엣 레이어 추가(알파 블렌드, 큰 size) |
| `far_contrast` 실패 | far 레이어의 알파·intensity를 올리거나, 밝은·어두운 배경 모두와 다른 색으로 |
| `near_occlusion` 실패 (fps) | `knobs.scale`·`density`를 낮추거나, 밝은 레이어의 lods를 `["combat","far"]`로 |
| `unknown key` | 오타입니다. `fix`에 나온 허용 키 중에서 고릅니다 |
| burst 정지 컷 경고 | `prewarm_sec` ≈ lifetime × 0.25 |
| 예산 경고 | count나 `knobs.density`를 낮추거나 `budget.high`를 올립니다 |

## 8. 예시

불꽃 튀는 폭발(모티프 2개, 덮어쓰기 최소):

```json
{ "version": "0", "name": "spark_burst", "prewarm_sec": 0.3,
  "bounds": { "min": [-1.5, 0, -1.5], "max": [1.5, 3, 1.5] },
  "layers": [
    { "name": "sparks", "motif": "burst", "emitter": { "position": [0, 1.5, 0] } },
    { "name": "flash", "motif": "burst", "count": 40, "emitter": { "position": [0, 1.5, 0], "speed": [0.1, 0.4] },
      "size": [0.9, 1.4], "color_start": [1, 0.6, 0.2, 0.5] } ] }
```

탑다운 게임용 소용돌이. 바람 줄기는 더 빠르게, 전체는 파란 쪽으로, 최소 줌 가독성은 끌어올림:

```json
{ "version": "0", "name": "storm", "camera": "topdown", "prewarm_sec": 3,
  "bounds": { "min": [-2.2, 0, -2.2], "max": [2.2, 4, 2.2] },
  "knobs": { "readability": 0.8, "color": { "hue": -20 } },
  "layers": [
    { "name": "funnel", "motif": "field", "count": 2500, "lods": ["near", "combat"] },
    { "name": "silhouette", "motif": "field", "count": 900, "lods": ["far"], "size": [0.25, 1.4],
      "color_start": [0.1, 0.28, 0.75, 0.8], "color_end": [0.2, 0.45, 0.9, 0.2], "blend": "alpha" },
    { "name": "bands", "motif": "trail", "count": 36, "knobs": { "speed": 1.5 } } ] }
```

오너 피드백 "겉이 짜쳐, 꽉 채워" → 레시피 diff 한 줄: `"knobs": { "density": 1.4, "intensity": 1.2 }`

더 많은 예: `samples/vfx/motifs/*.yun.vfx.json`(모티프별 1개), `samples/vfx/env/*.yun.vfx.json`(비·모닥불 연기·불씨·물보라), `samples/vfx/vortex_p3.yun.vfx.json`(4조합 게이트 통과본).
