# 07. AI VFX 1단계 — 레시피 v0와 헤드리스 리뷰 시트

AI VFX 설계(P1 "루프 먼저")의 구현입니다. 레시피 JSON 1개를 CLI 한 줄로 렌더해 정지 컷·GIF·콘택트 시트·비용 수치를 만듭니다.
메인 렌더 경로와 완전히 분리된 단독 렌더러라서 플레이어·에디터 결과에는 영향이 없습니다.

## 1. 사용법

```powershell
build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe vfx-review samples\vfx\vortex.yun.vfx.json --out out\vortex
```

| 옵션 | 기본값 | 설명 |
|---|---|---|
| `--out <dir>` | (필수) | 출력 폴더 |
| `--width`, `--height` | 384, 216 | 정지 컷·GIF 프레임 해상도 |
| `--fps` | 25 | GIF 프레임률이자 고정 시뮬레이션 스텝(1/fps 초) |
| `--seed <u64>` | 레시피 `seed` | 시드 덮어쓰기 |
| `--cost-width`, `--cost-height` | 1600, 900 | GPU 시간·오버드로 측정 해상도. `--cost-width 0`이면 측정 생략 |
| `--golden <dir>` | 없음 | 이전 리뷰 폴더의 `contact_sheet.png`와 SSIM/PSNR 비교(`ai_bridge::compare_png_files`) |

출력 폴더 구성:

- `stills/{dark,light}_{near,combat,far}_yawNNN.png` — 배경 2종 × 줌 3단계 × 8방향(45° 간격), 같은 시뮬레이션 시점
- `contact_sheet.png` — 위 48장을 6행 × 8열로 붙인 시트(행 = 배경 × 줌, 열 = 방향)
- `frames/frame_NNN.png`, `review.gif` — combat 줌·45° 시점·어두운 배경, `duration_sec × fps` 프레임, 무한 반복
- `review.json` — 시드, 카메라 포즈(`ai_bridge::ReviewCameraPose`), 오버드로, 골든 비교 결과. 같은 레시피·시드면 바이트 단위로 같음
- `gpu_cost.json` — 패스별 GPU ms(9회 중앙값), `vfx_ms`(시뮬 1스텝 + 그리기), `review_post_ms`(리뷰 전용 배경·블룸·톤맵), 예산 0.5ms 통과 여부. 타이밍이라 실행마다 조금씩 다름

카메라 프레이밍은 레시피 `bounds`를 `ai_bridge::compute_review_camera_poses`에 넣어 얻은 경계 구 반지름을 기준으로, 줌 단계별 배율(near 1×, combat 2×, far 4×)과 내려다보는 각도(-15°, -30°, -50°)를 적용합니다.

## 2. 레시피 형식 v0 (`schemas/yun.vfx.schema.json`)

선언형 JSON입니다. 최상위: `version`("0"), `name`, `seed`, `duration_sec`, `prewarm_sec`, `bounds{min,max}`, `layers[]`.
레이어 하나 = 이미터 + 힘 + 렌더러 + 재질입니다.

- `renderer`: `sprite`(카메라 정면 빌보드) | `ribbon`(파티클 궤적을 `ribbon_points`개 점으로 잇는 띠)
- `emitter`: `shape`(point·sphere·disc·ring), `position`, `radius`, `direction`, `spread`(0 = 방향 그대로, 1 = 반구, 2 = 전 방향), `speed[min,max]`
- `forces`: `gravity`, `drag`, `vortex{origin, axis, tangential, radial, lift, core_radius}`(랭킨 소용돌이), `noise{strength, frequency}`
- 재질: `size[start,end]`, `color_start`/`color_end`(RGBA, 선형), `intensity`(HDR 배율, 블룸 입력), `fade_in`, `blend`(`alpha` | `additive`)

`yr::render::load_vfx_recipe`가 스키마 검사(알 수 없는 키, 타입, 범위, 필수 필드, enum)와 의미 검사(레이어 이름 중복, 속도 min > max, 알파 > 1 등)를 하고, 실패하면 JSON 경로가 담긴 `SchemaValidationError`를 돌려줍니다. 예시는 `samples/vfx/vortex.yun.vfx.json`(소용돌이: 스프라이트 깔때기 + 리본 띠 + 알파 먼지)입니다.

## 3. 구조와 격리

```
apps/yunreal_cli (L4)  vfx_review_sheet.cpp ── 카메라·시트·GIF·JSON
                       gif_writer.cpp        ── 무의존 GIF89a 인코더(고정 6×6×6 팔레트 + 4×4 베이어 디더 + LZW)
engine/render/vfx (L2) vfx_recipe.cpp        ── 레시피 파서·검증
                       vfx_review_renderer.cpp / vfx_review_gpu.cpp
shaders/vfx/vfx_review.slang                 ── reset·simulate·background·draw·bloom·tonemap·overdraw
```

`VfxReviewRenderer`는 자체 `RenderGraph`에 `vfx_background → vfx_draw → vfx_bloom_prefilter → vfx_bloom_blur_h → vfx_bloom_blur_v → vfx_tonemap`을 등록합니다.
시뮬레이션(`vfx_simulate`)과 오버드로 측정은 별도 커맨드 리스트로 기록합니다.

- 메인 렌더 그래프, `hdr_lit` 합성, RHI 블렌드 모드, 기존 `GpuParticles`/`ParticleEmitter` 경로, 기존 셰이더와 GPU 상수 구조는 바꾸지 않았습니다.
- 블렌드는 기존 RHI 알파 블렌드(`SrcAlpha/InvSrcAlpha`) 하나로 처리합니다. `additive` 레이어는 아주 작은 알파 a' = 1/256과 색 `rgb·a / a'`를 내보내 사실상 프리멀티 가산이 됩니다(겹칠 때마다 배경이 1/256씩만 줄어듦). `alpha` 레이어는 일반 알파 블렌드입니다.
- 기본 꺼짐: `initialize()`는 CPU 패킹만 합니다. 셰이더 컴파일과 GPU 자원은 첫 `reset/advance/render` 때 만들고, 실패하면 경고를 1회 남긴 뒤 같은 오류를 캐시해 재시도하지 않습니다. 렌더러를 쓰지 않으면 어떤 패스도 등록되지 않습니다.

## 4. 결정성

- 시뮬레이션은 슬롯별 독립 계산(아토믹 없음)이고, 시드와 슬롯 번호로 만든 해시 난수만 씁니다.
- 모든 레이어를 레시피 순서·슬롯 순서대로 비인덱스 draw 한 번으로 그려 블렌드 순서가 고정됩니다.
- 같은 레시피·시드·옵션이면 `stills/`, `frames/`, `review.gif`, `contact_sheet.png`, `review.json`이 비트 단위로 같습니다(테스트 `vfx-review renders the sample vortex sheet bit-identically for one seed`). `gpu_cost.json`만 실행마다 다릅니다.
- 주의: NVRHI는 직전 디스패치와 같은 바인딩 세트를 다시 쓰면 UAV 배리어를 넣지 않습니다. 그래서 연속된 `vfx_simulate` 스텝은 상수 버퍼 슬롯 2개를 번갈아 바인딩해 매 스텝 배리어가 들어가게 합니다. 공유 RHI는 고치지 않았습니다.

## 5. 한계 (2단계 이후)

- 정렬 없음(슬롯 순서 고정). 소프트 파티클·조명·메인 HDR 블룸 연동, 줌별 LOD는 P2입니다.
- GIF는 고정 216색 팔레트라 어두운 그라데이션에 디더 무늬가 보입니다.
- 오버드로는 fp32 반감 방식이라 픽셀당 최대 150겹에서 잘립니다.
- 입력 상한: `advance()`는 한 번에 최대 `kVfxMaxAdvanceSteps`(4096)스텝이며 넘으면 `InvalidArgument`입니다(CLI 최대는 prewarm 30초 × 100fps = 3000). CLI는 정지 컷 48장과 클립 프레임을 메모리에 들고 GIF·시트를 만들기 때문에 `(48 + 프레임 수) × 폭 × 높이`가 2^28 픽셀(RGBA8 1 GiB)을 넘으면 GPU 작업 전에 거부합니다. GIF 인코더 자체에는 별도 총량 상한이 없습니다.
- 스키마 검증기는 위 키워드 부분집합만 지원합니다. 스키마 파일을 런타임에 읽으므로, 지원하지 않는 키워드나 타입이 틀린 키워드(예: 문자열 `minimum`)가 있으면 검사를 건너뛰지 않고 오류로 거부합니다.

## 6. 3단계 — AI 입구 (조절값·모티프·프로필·린터·카탈로그)

AI용 요약은 [docs/ai/vfx-catalog.md](../ai/vfx-catalog.md)에 있습니다. 이 절은 구현 위치와 규칙만 적습니다.

| 축 | 위치 | 동작 |
|---|---|---|
| 모티프 | `engine/render/vfx/src/vfx_authoring.cpp` `kMotifPresets` | `parse_vfx_recipe`가 스키마 검사 **전에** `motif`가 있는 레이어를 프리셋 위에 깊은 병합합니다(레이어 키가 이김). 모티프가 하나도 없으면 원문 그대로 읽습니다 |
| 조절값 | `bake_vfx_knobs` | 스키마·의미 검사 뒤에 레시피 × 레이어 조절값을 저수준 값에 굽고 항등값으로 되돌립니다. 모든 연산은 항등값일 때 건너뛰므로 기존 레시피는 비트 단위로 같습니다. 구운 뒤 의미 검사를 한 번 더 합니다 |
| 스타일 | `apply_vfx_style` | 파싱 끝에 적용합니다(`load_vfx_recipe(path, style)`로 덮어쓰기). `toon`은 레이어 `bands`(셰이더 단계화)와 색·발광 값을 바꿉니다 |
| 카메라 | `apps/yunreal_cli/src/vfx_review_sheet.cpp` `kCameraProfiles` | 리뷰 카메라 줌·피치와 게이트 기준값. `fps`는 near 스틸의 강한 가림(채널 차 ≥ 64/255) 비율 게이트를 더합니다 |
| 린터 | `lint_vfx_recipe` + `yunreal_cli vfx-lint` | 스키마·의미 오류 메시지는 모두 ` Fix: ...`로 끝납니다. 린터는 이를 `path / message / fix`로 나누고 정적 경고를 더합니다 |

렌더러 변경은 레이어 GPU 구조의 빈 칸 두 개만 씁니다.

- `misc.w` = `emission`(1 = burst): 모든 슬롯이 나이 0에서 함께 태어나고, 수명이 끝나면 `lifetime_sec` 주기가 될 때까지 그려지지 않다가 다시 함께 태어납니다. CPU 정렬도 기다리는 입자를 뺍니다
- `shading.w` = `bands`: 스프라이트 감쇠 `ceil(m·n)/n`, 조명 wrap `round(w·n)/n`. 리뷰(`fs_draw`, `fs_draw_p2`)와 메인 런타임(`fs_draw_main`) 모두 적용합니다

두 값 모두 기본 0이라 기존 셰이더 경로의 결과는 바뀌지 않습니다(P1·P2 리뷰 출력 sha256 동일).

## 7. 4단계 — 환경 이펙트 표현(팔레트·늘림 스프라이트·마스크·지면)

제주올레 환경 이펙트(비·모닥불 연기·불씨·바다 물보라)를 위해 레시피 v0에 선택 필드를 더했습니다. 평가와 결정 근거는 [exp_e_vfx_spec_eval/REPORT.md](../experiments/exp_e_vfx_spec_eval/REPORT.md)에 있습니다. 새 필드를 쓰지 않은 레시피는 파싱 결과가 같고, 렌더 경로의 기본값(카메라 정면, `soft`, 지면 없음)은 P1~P3과 같은 식입니다.

| 축 | 위치 | 동작 |
|---|---|---|
| 팔레트·hex 색 | `engine/render/vfx/src/vfx_palette.cpp` | 모티프 확장 뒤, 스키마 검사 전에 `palette`와 레이어 `color_start`/`color_end` 문자열(`$name`, `$name@a`, `#rrggbb[aa]`, `#…@a`)을 선형 RGBA 배열로 바꾸고 `palette` 키를 지웁니다. sRGB → 선형 변환, 알파는 선형. 오류는 `$.layers[i].color_start ... Fix:` 형식 |
| 늘림 스프라이트 | `draw_vertex`(`shaders/vfx/vfx_review.slang`) | `orient: velocity`면 긴 축 = 시선 평면에 투영한 속도, 머리는 입자 위치, 꼬리는 `속력 × stretch`만큼 뒤로. `aspect`는 길이/폭(카메라 정면 모드에서는 화면 위쪽 배율) |
| 마스크 | `sprite_mask` | `soft`(P1 식 `1 - r²`), `disc`, `spark`, `ring`, `puff`(입자별 시드 2옥타브 값 노이즈). 리뷰(`fs_draw`, `fs_draw_p2`)와 메인(`fs_draw_main`)이 같은 함수를 씁니다 |
| 지면 | `cs_simulate` | `forces.ground.response`가 `die`면 평면을 위에서 뚫은 입자에 상태 플래그(48바이트 상태의 [40] bit0)를 세워 수명 끝까지 숨기고(방출률 유지), `bounce`면 법선 속도 × `bounce`, 접선 속도 × (1 - `friction`)로 튕깁니다. CPU 정렬도 플래그 입자를 뺍니다 |
| 모티프 | `kMotifPresets` | `rain`, `smoke`, `embers`, `spray` 추가. 프리셋 색은 hex로 쓰고 팔레트 단계가 풉니다 |
| 조절값 | `bake_layer` | `scale`은 `forces.ground.height`도 키우고, `speed`는 `stretch`를 나눠 같은 줄기 길이를 유지합니다 |
| 린터 | `lint_vfx_recipe` | 움직이지 않는 velocity 스프라이트, 리본에 쓴 스프라이트 전용 필드, 지면 아래에서 아래로 쏘는 이미터를 경고합니다 |

GPU 레이어 구조는 14행(224 B)에서 16행(256 B)으로 늘었습니다: 14행 `stretch, aspect, ground height, bounce`, 15행 `orient, mask, ground mode, friction 비트`.

샘플: `samples/vfx/motifs/{rain,smoke,embers,spray}.yun.vfx.json`(모티프별 최소 예), `samples/vfx/env/{rain,campfire_smoke,embers,sea_spray}.yun.vfx.json`(층을 갖춘 제주올레용 예).

한계: 지면은 레시피 공간의 수평 평면 하나입니다(지형 높이·경사 없음). 착지 지점에서 자식 입자를 낳는 기능은 없어, 비의 땅 튐은 지면 근처 별도 `spray` 레이어로 근사합니다. 카메라를 따라다니는 비 볼륨도 없습니다(레시피 `bounds` 안에서만 내림).
