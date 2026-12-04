# AI VFX 3단계 — AI 입구(의미 조절값·모티프·프로필·린터·카탈로그) 보고서

- 작성일: 2026-12-05
- 브랜치: `peace03/vfx-p3` (기준 `peace03/vfx-p2` `09d8fe3`). main 병합·push는 하지 않았습니다.
- 범위: VFX 모듈(`engine/render/vfx`, `vfx_recipe.hpp`, `shaders/vfx/vfx_review.slang`), 리뷰 CLI(`vfx_review_sheet.*`, `main.cpp` 도움말·분기), 스키마, 샘플, 문서만 바꿨습니다. 공유 렌더·런타임·ECS는 건드리지 않았습니다.

## 0. 요약

| 목표 | 결과 | 위치 |
|---|---|---|
| 1. 공통 의미 조절값 7종 | `knobs{intensity, scale, speed, density, lifetime, readability, color{hue, saturation}}`. 레시피·레이어 두 단계, 파싱 때 저수준 값에 구움. 기본값이면 비트 동일 | `bake_vfx_knobs` |
| 2. 모티프 | **6종 구현**: burst, sustained, trail, field, ambient, impact. **2종 미구현**: screen, decal·dissolve (쓰면 고칠 방법이 담긴 오류) | `kMotifPresets`, `samples/vfx/motifs/` |
| 3. 스타일 2종 × 카메라 2종 | realistic·toon, topdown·fps. `vortex_p3`가 **4조합 모두 게이트 통과**(종료 코드 0) | `apply_vfx_style`, `kCameraProfiles` |
| 4. 린터 | `yunreal_cli vfx-lint`: 모든 오류에 `path`·`message`·`fix`. 종료 코드 0(오류 없음, 경고 허용) / 2(오류) / 1(사용법·파일) | `lint_vfx_recipe`, `handle_vfx_lint` |
| 5. LLM용 카탈로그 | `docs/ai/vfx-catalog.md` 7.8KB(약 3천 토큰), 예시 JSON 3개는 테스트가 그대로 파싱 | |

- **기존 경로 비트 동일**: 변경 전 빌드로 만든 리뷰 출력 3종(`vortex` P1 126개 파일, `vortex_p2 --p2` 135개, `vortex --p2` 135개)과 변경 후 출력이 **모두 sha256 동일**합니다. `gpu_cost.json`은 타이밍이라 뺐습니다.
- **ctest**: **510개 중 510개 통과**(1367초). 프로젝트 컴파일 경고 0건. 첫 실행에서 1건(`every C++ field is declared by the schema`)이 실패했습니다. 직렬화한 구조체의 `"motif": ""`를 스키마 enum이 거부한 진짜 결함이라, 빈 모티프를 '모티프 없음'으로 처리하도록 고친 뒤 전체를 다시 돌렸습니다.
- 커밋: `05248fa`(엔진: 조절값·모티프·스타일·셰이더·스키마·린터 코어), `a464c69`(CLI: 카메라 프로필·`--style`·`vfx-lint`), `614cf63`(샘플·테스트), `64c0ee3`(카탈로그·07 문서), 이 보고서 커밋

## 1. 공통 의미 조절값

| 조절값 | 묶인 저수준 값 |
|---|---|
| `intensity` | intensity, emissive |
| `scale` | 이미터 위치·반경·속도, size, gravity, vortex(origin·tangential·radial·lift·core_radius), noise(strength ×k, frequency ÷k), soft. 레시피 단계면 bounds도 |
| `speed` | 이미터 속도·vortex·noise ×k, gravity ×k², drag ×k, lifetime ÷k |
| `density` | count |
| `lifetime` | lifetime ×k, count ×k (방출률 count/lifetime 유지) |
| `readability` | far LOD를 그리는 레이어만: size·count ×(1+r), 알파를 1 쪽으로 r/2 |
| `color` | color_start·color_end의 회색축 기준 색상 회전(도)과 Rec.709 휘도 기준 채도 배율 |

- 레시피 조절값과 레이어 조절값은 곱합니다(hue·readability는 더함). 구운 뒤에는 항등값으로 되돌려 다시 구워도 같습니다.
- 항등값 연산은 모두 건너뛰므로 결과가 비트 단위로 같습니다. 테스트가 `knobs`를 명시적 기본값으로 넣은 `vortex_p2`와 원본을 직렬화해 비교합니다.
- 조절값이 입자 한계를 넘기면 "(after knobs)"가 붙은 오류와 고칠 방법을 냅니다.

### 피드백 한 줄로 게이트 고치기 (전후 비교)

![readability 0.3 → 0.8](img/02_readability_knob.png)

- `vortex_p3`를 탑다운으로 리뷰하면 최소 줌 점유가 기준 2%에 못 미칩니다. 게이트 hint는 "far LOD 레이어의 density/size를 올려라"였습니다.
- 레시피에서 `knobs.readability` **한 값만** 바꿔 통과했습니다.

| readability | 사실×탑다운 far 점유(최악) | 툰×탑다운(1차 툰 프로필 기준, 10절) | 종료 코드 |
|---|---|---|---|
| 0.3 | 1.62% | 1.76% | 2 / 2 |
| 0.6 | 1.94% | 2.09% | 2 / 0 |
| 0.8 (최종) | **2.16%** | **2.29%** | 0 / 0 |

## 2. 모티프

레이어에 `"motif": "<이름>"`을 쓰면 그 프리셋 위에 레이어가 깊은 병합됩니다. 레이어에 직접 쓴 키가 이기고, 중첩 객체(`emitter`, `forces`)는 키 단위로 병합됩니다. 병합은 스키마 검사 전에 일어나므로, 프리셋이 `renderer`·`count`·`lifetime_sec`을 채워 줍니다. 모티프가 없는 레시피는 원문을 그대로 읽어서(u64 시드도 손실 없음) 기존 결과가 바뀌지 않습니다.

![모티프 6종 (위: near, 아래: combat)](img/05_motifs.png)

왼쪽부터 burst, sustained, trail, field, ambient, impact입니다(`samples/vfx/motifs/*.yun.vfx.json`).

| 모티프 | 표현 방법 | 정직성 |
|---|---|---|
| burst | **새 방출 모드 `emission: "burst"`**: 모든 슬롯이 나이 0에 함께 태어나고, 수명이 끝나면 `lifetime_sec` 주기까지 숨었다가 다시 함께 태어남 | 렌더러에 원래 없던 기능이라 셰이더에 추가(아래 4절) |
| sustained | 연속 방출 + 상승(vortex lift) + 노이즈 | 기존 기능 |
| trail | 리본 렌더러 + 소용돌이 | 이미터가 움직이지 않으므로 "무기를 따라가는 트레일"은 아님. 입자 궤적 띠임 |
| field | 랭킨 소용돌이 장 | 기존 기능 |
| ambient | 넓은 disc 이미터, 느린 상승·노이즈 | 기존 기능 |
| impact | burst + 위쪽 반구 + 중력 | 지면 충돌·반사는 없음(입자가 지면을 통과하며 깊이로 가려짐) |
| **screen** | **미구현** | 화면 왜곡·흔들림·비네트 패스가 없습니다. 쓰면 `"screen" is not a motif yet (needs a screen/decal renderer plugin, P6)` 오류 |
| **decal·dissolve** | **미구현** | 데칼 투영·메시 디졸브 렌더러가 없습니다. 같은 오류 |

## 3. 스타일 2종 × 카메라 2종

### 3.1 프로필

- 스타일 (`style` 또는 `--style`)
  - `realistic`: 변경 없음
  - `toon`(리뷰 반영 후, 10절): 모든 레이어 `bands 2`, 채도 ×1.8, 가산 레이어 intensity ×0.5, 알파 블렌드 레이어 알파 ×1.5(최대 1), emissive ×0.5
  - `bands`는 셰이더에서 스프라이트 감쇠를 `ceil(m·n)/n`(딱딱한 가장자리), 조명 wrap을 `round(w·n)/n`(셀 셰이딩)으로 끊습니다
- 카메라 (`camera` 또는 `--camera`). 게이트 기준은 레시피 값과 프로필 값 중 엄격한 쪽입니다.

| 프로필 | near / combat / far (거리 배율, 피치) | 게이트 |
|---|---|---|
| review (기존) | 1× -15°, 2× -30°, 4× -50° | 레시피 readability |
| topdown | 1× -50°, 2× -60°, 3× -70° | far 점유 ≥ **2%**(설계의 RTS 기준), 대비 ≥ 0.06 |
| fps | 1× -5°, 2× -8°, 4× -10° | far 점유 ≥ 0.5%, 대비 ≥ 0.06, **near 화면 가림 ≤ 30%**(설계의 FPS 기준) |

- 화면 가림 = 어느 채널이든 64/255 이상 바뀐 픽셀 비율. near 스틸 16장 중 최악값을 씁니다.
- 탑다운 far를 4×가 아닌 3×로 둔 이유: P2 보고서대로 4× 리뷰 카메라에서는 바운드 구 전체가 화면의 약 1.7%라 2%를 원리상 넘을 수 없습니다. 3×면 바운드 구가 약 3%이고, 투영 크기 s ≈ 0.26이라 LOD는 여전히 far입니다.

### 3.2 4조합 리뷰 시트 (`samples/vfx/vortex_p3.yun.vfx.json`, high 단계)

![4조합](img/01_four_combos.png)

열: near, combat, far(어두운 배경), far(밝은 배경). 모두 yaw 45°.

| 조합 | far 점유 | far 대비 | near 가림 | 종료 코드 |
|---|---|---|---|---|
| realistic × topdown | 2.16% (≥2%) | 0.082 | – | 0 |
| toon × topdown | 2.39% | 0.159 | – | 0 |
| realistic × fps | 0.89% (≥0.5%) | 0.089 | 5.5% (≤30%) | 0 |
| toon × fps | 0.97% | 0.165 | 5.8% | 0 |
| (참고) review 기본 | 1.07% | – | – | 0 |

- 같은 레시피 파일을 플래그만 바꿔 돌렸습니다. 이 조합은 테스트(`vortex_p3 passes the gates in all four style x camera combinations`)로 고정했습니다.
- `vortex_p3`는 `vortex_p2`를 모티프 + 덮어쓰기로 다시 쓴 것입니다(250줄 → 30줄). 렌더 결과는 같지 않습니다. 모티프 프리셋의 기본값(예: field의 color_end, trail의 lifetime_jitter)이 일부 남습니다.

![툰 확대: 왼쪽 2장 far 실루엣(사실/툰), 오른쪽 2장 fps near 먼지(사실/툰)](img/04_toon_crop.png)

![fps near: 위 사실, 아래 툰](img/03_style_near.png)

- 툰에서는 far 실루엣이 평평하고 진한 하늘색 면이 되고, 깔때기는 흰 번짐이 줄어 색이 남으며, 먼지(조명 받는 알파 레이어)는 딱딱한 갈색 원판으로 끊깁니다.
- **한계**: 작은 가산 입자가 많은 레이어(깔때기·띠)에서는 차이가 작습니다. 외곽선, 플립북 프레임 스텝은 텍스처·후처리가 없어 구현하지 않았습니다.

## 4. 렌더러 변경 (VFX 셰이더만)

레이어 GPU 구조(224바이트)의 빈 칸 두 개를 썼습니다. 크기는 그대로입니다.

- `misc.w` = burst 여부
  - `cs_reset`: burst면 나이 0(엇갈림 없음)
  - `cs_simulate`: burst 입자는 수명이 끝나도 `lifetime_sec` 주기 전까지 상태를 그대로 두고, 주기가 되면 `age -= lifetime_sec` 후 다시 태어남
  - `draw_vertex`: 기다리는 입자는 degenerate. CPU 정렬(`build_draw_order`)도 기다리는 입자를 뺌
- `shading.w` = `bands`: `shade_particle`(리뷰), `fs_draw_p2`, `fs_draw_main`(메인 런타임)에서 감쇠·조명 단계화
- 두 값이 0이면 분기를 타지 않습니다. 연속 방출의 `age - life` 식도 같은 값을 냅니다(비트 동일 확인).
- 메인 런타임(`VfxEffects`)은 같은 `vfx_review.slang`의 `cs_reset`·`cs_simulate`·`vs_draw_p2`와 같은 `pack_layers`를 씁니다. 그리고 `load_vfx_recipe`로 레시피를 읽으므로 모티프·조절값·스타일·burst가 게임에도 적용됩니다. 런타임 코드는 바꾸지 않았습니다. burst 동작은 10절의 런타임 테스트로 확인했습니다. 런타임 정렬은 리드백이 2프레임 늦어 기다리는 입자도 목록에 두지만, 정점 셰이더가 degenerate로 지웁니다.

## 5. 린터

```text
yunreal_cli vfx-lint <recipe.json> [--style realistic|toon]
```

- 출력(JSON): `{ok, recipe, errors, warnings, issues[{severity, path, message, fix}]}`
- 종료 코드: 0 오류 없음(경고는 허용), 2 오류 있음, 1 사용법·파일 오류
- 오류: 스키마·의미 검사 메시지가 전부 ` Fix: ...`로 끝나게 바꿨습니다. 예시는 아래와 같습니다.
  - 알 수 없는 키 → 허용 키 목록
  - 범위 밖 → 허용 범위
  - enum → 허용 값
  - 필수 키 누락 → "추가하거나 그 키를 채우는 motif를 쓰라"
  - 없는 모티프 → 모티프 목록(screen·decal·dissolve는 P6 안내)
- 경고(`lint_vfx_recipe`, 스키마로 못 잡는 것)

| 경고 | fix |
|---|---|
| 레이어가 보이지 않음(알파·intensity·size가 양 끝 모두 0) | 알파·intensity·size를 올리거나 레이어 삭제 |
| 이미터가 bounds 밖 | bounds를 키우거나 이미터를 안으로 |
| burst 정지 컷이 수명 끝에 걸림 | `prewarm_sec` ≈ lifetime × 0.25 (값 제시) |
| 리본이 `ribbon_points`를 다 기록하기 전에 죽음 | ribbon_points를 (값)으로 낮추거나 lifetime 증가 |
| far LOD 레이어 없음(가독성 게이트 실패 예고) | 레이어 lods에 far 추가 또는 실루엣 레이어 |
| count 합 > budget.high | count·`knobs.density`를 낮추거나 budget.high 증가 |

```json
{"severity": "error", "path": "$.layers[0]", "message": "unknown key \"densty\".",
 "fix": "remove it or use one of: name, motif, emission, bands, knobs, renderer, count, ..."}
```

## 6. LLM용 카탈로그

- `docs/ai/vfx-catalog.md`, 7,805바이트(한국어 + JSON, 약 3천 토큰)
- 구성: 작업 순서 → 레시피 뼈대 → 모티프 표 → 조절값 표 → 스타일·카메라 → 실패별 고치는 법 → 예시 3개(폭발, 탑다운 소용돌이, 피드백 diff 한 줄)
- 테스트가 확인하는 것: 예시 JSON 블록이 모두 파싱됨, 모티프·스타일·카메라·조절값 이름이 모두 실림, 12KB 미만

## 7. 비용 (ms)

GPU 시간은 실행마다 크게 흔들립니다(같은 바이너리에서 0.03~0.2ms). 그래서 변경 전·후 바이너리를 번갈아 3번씩 같은 레시피로 쟀습니다. `vortex_p2 --p2`, 1600×900, 9회 중앙값입니다.

| 실행 | vfx_ms (시뮬 1스텝 + 그리기) | CPU 정렬 ms | 단계별 vfx_ms low / medium / high |
|---|---|---|---|
| 변경 전 1 / 2 / 3 | 0.173 / 0.182 / 0.181 | 1.58 / 1.54 / 1.56 | 0.063·0.082·0.096 / 0.066·0.083·0.104 / 0.069·0.089·0.108 |
| 변경 후 1 / 2 / 3 | 0.184 / 0.183 / 0.187 | 1.59 / 1.58 / 1.57 | 0.068·0.086·0.104 / 0.073·0.090·0.111 / 0.070·0.087·0.104 |

- 평균 vfx_ms 0.179 → 0.185(+0.006ms, 잡음 범위). 예산 0.5ms 안입니다.
- 조절값·모티프·스타일은 파싱 때 한 번 구우므로 프레임 비용이 없습니다.

`vortex_p3` 4조합(같은 조건, 1회):

| 조합 | vfx_ms | CPU 정렬 ms | 입자 수 low / medium / high |
|---|---|---|---|
| realistic × topdown | 0.200 | 1.60 | 599 / 2393 / 4785 |
| realistic × fps | 0.198 | 1.62 | 같음 |
| toon × topdown | 0.187 (10절 툰) | 1.58 | 같음 |
| toon × fps | 0.107 (10절 툰) | 1.65 | 같음 |

- 입자 수는 `vortex_p2`(high 4036)보다 많습니다. `readability 0.8`이 실루엣 레이어 count를 1.8배로 늘렸기 때문입니다.

## 8. 한계

- 모티프 screen, decal·dissolve는 렌더러 플러그인이 없어 만들지 않았습니다(오류로 안내).
- trail은 고정 이미터의 입자 궤적입니다. 움직이는 무기·발사체를 따라가는 트레일은 이미터 이동(런타임 엔티티 위치)이 필요합니다.
- impact에는 지면 충돌이 없습니다(입자가 지면 아래로 내려가 깊이로 가려짐).
- burst는 `lifetime_sec`마다 반복됩니다. 한 번만 터지고 끝나는 일회성 방출과 트리거는 없습니다.
- 툰 스타일은 단계화·채도·발광·알파만 바꿉니다. 외곽선과 플립북 프레임 스텝은 없습니다. 작은 가산 입자 하나하나는 2단계로 끊겨도 크기가 작아 차이가 잘 보이지 않습니다(큰 실루엣·먼지에서 주로 보임).
- 카메라 프로필의 기준값(탑다운 3× 줌, fps 가림 기준 64/255)은 리뷰 카메라 기준입니다. 실제 게임 카메라와의 대응은 P5 벤치마크에서 확인해야 합니다.
- 카탈로그 토큰 수는 바이트 수로만 근사했습니다(토크나이저 미사용).
- 커밋은 단계별로 나누되 같은 파일(`vfx_authoring.cpp`, `vfx_review_sheet.cpp`)이 여러 단계에 걸쳐 있어 엔진·CLI·샘플/테스트·문서 단위로 묶었습니다.

## 9. 검증 기록

- `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`: 510/510 통과, 경고 0
- 새 테스트(`tests/unit/anim_vfx/test_vfx_authoring.cpp`, 태그 `[p3]`) 12개: 항등 조절값 비트 동일, 조절값별 효과, 한계 초과 오류, 모티프 병합, 미구현 모티프 오류, 스타일, 카메라 프로필, 스키마 오류 fix, 린터 경고, `vfx-lint` 종료 코드, 카탈로그 파싱·크기, 4조합 게이트(Vulkan)
- 비트 동일: 변경 전 빌드(같은 워크트리를 원본으로 되돌려 빌드)와 변경 후 빌드로 P1·P2 리뷰 출력 396개 파일 sha256 비교, 차이 0(최종 바이너리로 다시 확인)

## 10. Codex 교차 리뷰 반영

| 지적 | 확인 결과 | 조치 |
|---|---|---|
| 1. 조절값에 유한성 검사 없음 (`check_knobs`) | **해당 없음**. `check_knobs` 함수는 없습니다. 조절값도 스키마 검증기(`validate`)를 거치며, 모든 숫자에 `isfinite`와 스키마 범위를 검사합니다. `NaN`·`Infinity`·`1e999`는 JSON이 아니라 파싱 단계에서 거부됩니다. `1e39` 같은 큰 값은 f32로 바꾸기 전에 double로 범위 검사됩니다 | 회귀 테스트 추가: 조절값 8개 × 레시피·레이어 × {NaN, ±Infinity, ±1e39, 1e999, 최대+α} 모두 거부. 범위 오류는 경로와 `Fix: keep it within`을 포함 |
| 2. burst가 메인 런타임에서 동작하는 증거 없음 | 런타임은 같은 셰이더 진입점과 같은 레이어 패킹을 씁니다(4절) | 런타임 테스트 추가(`Runtime VFX: burst emission spawns together and waits for the next burst`). 같은 레시피를 burst와 continuous로 바꿔 렌더합니다. 0.1초에는 burst가 continuous보다 3배 넘게 화면을 바꿉니다(함께 태어남). 0.95초에는 continuous가 burst보다 3배 넘게 바꿉니다(죽은 burst 입자가 다음 주기를 기다리며 숨음) |
| 3. 카탈로그 예시가 실제로 린트를 통과하는지 | `docs/ai/vfx-catalog.md`는 BOM 없는 UTF-8입니다. JSON 블록 3개를 `yunreal_cli vfx-lint`로 돌린 결과 모두 종료 코드 0, 오류 0, 경고 0 | 카탈로그 테스트가 파싱에 더해 `lint_vfx_recipe` 무경고까지 검사 |
| 4. 4조합 시트에서 툰 차이가 거의 안 보임 | **맞음**. 가산 깔때기가 흰색으로 날아가 단계화·채도 차이가 묻혔습니다 | 같은 셰이더 안에서 데이터 값만 바꿨습니다. bands 3→2, 채도 ×1.3→×1.8, 가산 intensity ×0.75→×0.5, 알파 레이어 알파 ×1.5. 3.2절 시트·확대 이미지를 새로 찍었습니다. 툰의 far 대비가 0.098→0.159로 올랐고, 4조합 모두 여전히 통과(종료 코드 0) |

- 비트 동일: 툰 변경은 `style: "toon"`일 때만 적용되므로, P1·P2 리뷰 출력 sha256 동일은 그대로입니다(커밋 뒤 재확인: 396개 파일 차이 0).
- ctest: **512개 중 512개 통과**(1297초, 새 테스트 2개 포함), 프로젝트 컴파일 경고 0건
- 커밋: `f39b2af`(툰 값 조정 + 조절값·카탈로그 테스트), `01996b0`(런타임 burst 테스트), 이 보고서 커밋

