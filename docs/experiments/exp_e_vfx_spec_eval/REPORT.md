# 실험 보고서: 외부 JSON→셰이더 VFX 애드온 평가와 YunReal VFX 레시피 v0 환경 이펙트 확장

## 1. 범위

- 평가 대상: Pluh Inc.가 MIT로 공개한 Godot 4용 VFX 애드온과 에이전트 스킬(2026년판, 이하 "외부 애드온"). 상표 조건(TRADEMARKS)에 따라 이 저장소의 코드·문서·식별자에는 그 제품명과 로고를 쓰지 않습니다.
- 방법: 이 작업 공간 밖 임시 폴더(`%TEMP%` 아래)에 얕은 클론을 만들어 문서·스키마·예제·런타임 소스를 읽기만 했고, 평가 뒤 폴더를 지웠습니다. 플러그인·스킬은 이 PC의 Claude·Codex에 설치하지 않았습니다.
- 클린룸 원칙: 외부 애드온의 코드(GDScript·Godot 셰이더·실험용 HLSL)는 YunReal로 복사하지 않았습니다. 가져온 것은 설계 아이디어(팔레트 참조 색, 속도 방향 늘림 스프라이트, 마스크 모양, 지면 충돌, 환경 이펙트의 층 구성)뿐이며, 수식과 프리셋 값은 YunReal 레시피 필드 범위에서 새로 정했습니다. MIT 저작권 고지는 `THIRD_PARTY_LICENSES.md`에 남겼습니다.

## 2. 외부 애드온 요약

| 구성 | 내용 |
|---|---|
| 명세 형식 | 이펙트 1개 = JSON 1개. `space`(2d/3d), `duration`, `palette`(`$core` 같은 이름 색), `events`(hit_stop·shake·cue), 레이어 10종(`sprite`, `burst`, `trail`, `beam`, `decal`, `light`, `screen` …), 값마다 곡선(`curve`) |
| 재질 | 레이어마다 셰이더 노드 그래프(19종: `noise`, `shape`, `gradient_map`, `flipbook`, `depth_fade` …)를 Godot 셰이더 언어(GLSL 방언)로 컴파일 |
| 파티클 | 시뮬레이션 없이 나이의 닫힌 식(항력·중력 해석해, 지면 착지 뉴턴법, 바운스 등비급수)으로 정점 셰이더에서 위치 계산 → 임의 프레임 시크와 결정성 |
| 스타일 12종 | `realistic`, `toon`, `anime`, `dark_fantasy`, `cyberpunk`, `pixel_art`, `ink`, `painterly`, `flipbook_drawn`, `hologram`, `retro_3d`, `storybook`. 레이어 역할(`role`)별 배율·재블렌드, 후처리 패스 11종(외곽선·하프톤·디더·픽셀화 …), 6종은 전용 키트 텍스처 |
| 뼈·몸 부착 | 리그를 헤드리스로 읽어 뼈+오프셋 트랙을 `motion` 파일로 굽고, 레이어가 앵커(뼈 1개·2개·표면 점들)를 따라감 |
| 화풍 맞추기 | 스크린샷에서 배경·강조색, 픽셀 크기, 외곽선, 가장자리 경도, 글로를 측정해 하우스 스타일 초안 JSON을 만듦(모양은 사람이 판단) |
| 에이전트 스킬 | 계획 → 작성 → 검증(경로 있는 오류 + 폴리시 경고) → 콘택트 시트 → 체크리스트 비평 → 수정 4회 → 변형 3개의 루프 |

## 3. YunReal 현황과의 대조

YunReal에는 이미 AI VFX P1~P3가 있습니다(`docs/architecture/07-ai-vfx-review.md`, `docs/ai/vfx-catalog.md`): 레시피 v0(`*.yun.vfx.json`) + 스키마 검증(경로·Fix 힌트) + 모티프 6종 + 조절값(knobs) + 스타일 2종(`realistic`, `toon`) + 린터 + `vfx-review` 헤드리스 리뷰 시트(배경 2 × 줌 3 × 방향 8, 가독성 게이트) + 메인 렌더 그래프 합성(`VfxEffect` 컴포넌트). 즉 외부 애드온의 "루프"(검증 → 시트 → 게이트)는 이미 있고, 빈 곳은 **표현력**입니다.

| 후보 | YunReal 현황 | 가치 | 이식 방법·규모 | 결정 |
|---|---|---|---|---|
| 팔레트·이름 색(`$name`, `#hex`) | 색은 선형 RGBA 숫자 배열만 | AI가 sRGB hex로 생각하고 한 곳에서 색을 바꿈. 화풍 맞추기의 출력 형식이 됨 | 스키마 검증 전 JSON 전처리(모티프 확장과 같은 위치), ~150줄 | **이번에 구현** |
| 속도 방향 늘림 스프라이트(`orient`, `stretch`, `aspect`) | 카메라 정면 정사각 빌보드만 | 비 줄기·불씨·튀는 물방울의 필수 표현. 없으면 비가 "점"으로 보임 | 레이어 GPU 행 1개 + 정점 셰이더 분기, ~80줄 | **이번에 구현** |
| 스프라이트 마스크 모양(`mask`) | 원형 `1 - r²` 감쇠 1종 | 연기(노이즈로 깎인 퍼프)·불티(날카로운 심)·고리 | 프래그먼트 함수 1개(리뷰·메인 공용), ~40줄 | **이번에 구현**(soft·disc·spark·ring·puff) |
| 지면 충돌(`forces.ground`) | 없음(수명으로만 소멸) | 비가 공중에서 사라지지 않고 땅에서 끝남, 물보라·튀김이 땅에서 튐 | 시뮬레이션 단계에 평면 판정 + 상태 플래그, ~40줄 | **이번에 구현**(die·bounce) |
| 환경 모티프·샘플 | 모티프 6종(전투·마법 위주) | 제주올레의 비·모닥불 연기·불씨·바다 물보라 | 프리셋 JSON 4개 + 샘플 4개 | **이번에 구현** |
| 재질 노드 그래프 → 셰이더 컴파일 | 고정 셰이더 1개(레시피별 컴파일 없음) | 높음(모양 자유도)이나 Slang 런타임 컴파일·파이프라인 캐시·검증기 노드 타입 검사가 필요 | 노드 IR + Slang 코드 생성 + 파이프라인 캐시, 2~3천 줄 | **보류**: 마스크 5종으로 환경 이펙트는 충분. 노드 그래프는 P6 렌더러 플러그인과 함께 |
| 스타일 12종 | 2종 | 중간. 대부분 후처리 패스(외곽선·픽셀화·하프톤)와 키트 텍스처에 기대는데, YunReal VFX에는 이펙트 단위 후처리와 텍스처 샘플링이 없음 | 역할(`role`) 필드 + 스타일 JSON 데이터화 + 후처리 패스, 1.5~2천 줄 | **보류**: 정직하게 표현 가능한 것은 `dark_fantasy`·`cyberpunk` 정도의 색 변환뿐이라 지금 늘리면 이름만 다른 색 필터가 됨 |
| 뼈·몸 부착 | `VfxEffectInstance`는 위치 하나 | 캐릭터 이펙트에는 높음, 환경 이펙트에는 낮음 | `yr_animation` 관절 행렬 → 런타임에서 인스턴스 위치·방향 갱신(L4), 부착 지점 배열, 400~600줄 | **보류**: 제주올레 우선순위(환경)와 무관. 런타임 소유 파일(`runtime_sim`)을 건드려야 함 |
| 스크린샷 화풍 맞추기 | 없음 | 중간. 이번 팔레트 형식이 출력 대상 | `yunreal_cli vfx-palette <png>` (k-means 강조색 → `palette` JSON), 300줄 내외 | **다음 단계 후보**(팔레트가 들어간 뒤라 싸짐) |
| 에이전트 스킬 | `docs/ai/vfx-catalog.md`(LLM용 12 KB 상한) | 폴리시 체크리스트의 핵심(층 3단: 주·부·세부, 뜨거운 심→식은 가장자리, 공중 소멸 금지) | 카탈로그에 환경 절과 체크 3줄 추가 | **이번에 반영**(설치형 스킬은 만들지 않음) |

## 4. FormFrame 로드맵과의 관계

- 재사용: P0의 "AI JSON 응답 규약"(오류에 `path`·`fix`)은 VFX 쪽이 먼저 쓰던 형식과 같습니다. 이번 확장도 모든 새 오류 메시지를 `... Fix: ...`로 끝내 `vfx-lint`의 `path / message / fix` 분해와 `output_mode:"gate"` 요약에 그대로 맞습니다.
- 룩 프리셋(`jeju_morning_haze` 등)은 씬 조명·후처리이고, 이번 `lit` 연기·물보라는 그 조명을 받는 쪽입니다. 겹치지 않습니다.
- `camera.frame_qa`·mesh-qa·QA batch DAG(P1, `exp-ff-p1-qa-dag` 브랜치): 이번 작업은 `engine/render/vfx`, `shaders/vfx`, `schemas/yun.vfx.schema.json`, VFX 문서·시험·샘플만 바꾸며 `engine/ai_bridge`·`engine/scene`·mesh 파일은 건드리지 않습니다. 순서 조정은 필요 없습니다. 나중에 QA DAG 노드로 `vfx-lint`/`vfx-review --p2`를 붙이면 됩니다(P1 병합 뒤).

## 5. 제주올레 환경 이펙트 가치

비(줄기 + 땅 튀김), 모닥불 연기(조명 받는 퍼프), 불씨(늘린 가산 불티, 상승 + 소용돌이 노이즈), 바다 물보라(포물선 물방울 + 안개)는 제주올레 장면의 날씨·야영·해안 분위기를 직접 채웁니다. 기존 모티프만으로는 비가 점 구름, 연기가 매끈한 원판으로 보여 쓰기 어려웠습니다. 이번 4개 필드(팔레트·늘림·마스크·지면)가 그 차이를 메웁니다.

## 6. 라이선스 확인

| 항목 | 라이선스 | 처리 |
|---|---|---|
| 코드·문서 | MIT, Copyright (c) 2026 Pluh Inc. | 코드 미복사, 설계만 참고. 고지는 `THIRD_PARTY_LICENSES.md`에 유지 |
| 제품명·고양이 로고·아이콘 이미지 5개 | 상표, MIT 범위 밖 | 사용 안 함(코드·문서·식별자·커밋 어디에도) |
| 랜딩 페이지 글꼴(Geist, Jersey 10) | SIL OFL 1.1 | 사용 안 함 |
| 모션 픽스처(KayKit 캐릭터 기반)·스테이지 바위(Poly Haven) | CC0 1.0 | 사용 안 함 |
| 데모 스크린샷·격투 캐릭터 | Pluh Inc. 게임 자산, MIT 아님 | 사용 안 함 |
| 형식 태그·확장자(`.vfx.json` 계열) | 상표 조건상 포크 호환용 | YunReal은 자체 `version: "0"` + `*.yun.vfx.json` 유지 |

GPL 계열 자산은 없었습니다.

## 7. 성공 기준(구현 전에 정함)

1. **명세 검증·컴파일 시험**: 팔레트 참조(`$name`, `$name@alpha`, `#rrggbb[aa]`)와 새 필드가 스키마·의미 검사를 통과하고, 잘못된 참조·범위·조합은 경로와 `Fix:`가 있는 오류로 거부됩니다. 새 필드를 쓰지 않은 레시피는 파싱 결과가 이전과 같습니다.
2. **Vulkan 렌더 증거**: 비·모닥불 연기·불씨·바다 물보라 4개 샘플이 `vfx-review --p2`에서 게이트를 통과(종료 코드 0)하고, 스틸 PNG를 이 폴더에 남깁니다. Vulkan 검증 오류 0.
3. **효과 측정**: 같은 레이어에서 `orient: velocity` + `stretch`가 카메라 정면 정사각보다 줄기 방향(세로) 화면 길이가 길어지는 것을 시험으로 확인, 지면 `die`가 지면 아래 입자를 남기지 않는 것을 상태 읽기로 확인.
4. **기존 시험 전부 통과**: `scripts/build.ps1 -Preset windows-msvc-debug -Test`, `/W4 /WX` 경고 0.
5. **AI 규약 일관성**: 카탈로그 예시가 파싱·린트 무경고, 카탈로그 12 KB 상한 유지, 새 오류는 `Fix:` 형식.

## 8. 구현 결과

### 8.1 변경 요약

| 영역 | 파일 |
|---|---|
| 레시피 필드 | `engine/render/include/yunreal/render/vfx_recipe.hpp`(`VfxGroundDesc`, 레이어 `orient`·`stretch`·`aspect`·`mask`, 모티프 4종, `parse_vfx_hex_color`), `schemas/yun.vfx.schema.json` |
| 팔레트·hex 색 | `engine/render/vfx/src/vfx_palette.{hpp,cpp}`(신규), `vfx_recipe.cpp`(모티프 확장 뒤 호출) |
| 모티프·조절값·린터 | `engine/render/vfx/src/vfx_authoring.cpp` |
| GPU | `vfx_review_internal.hpp`(`LayerGpu` 224 → 256 B), `vfx_review_gpu.cpp`(패킹), `vfx_review_sort.cpp`(지면 소멸 입자 제외), `shaders/vfx/vfx_review.slang`(늘림 스프라이트·`sprite_mask`·지면) |
| 샘플 | `samples/vfx/motifs/{rain,smoke,embers,spray}.yun.vfx.json`, `samples/vfx/env/{rain,campfire_smoke,embers,sea_spray}.yun.vfx.json` |
| 시험 | `tests/unit/anim_vfx/test_vfx_env.cpp`(신규 9케이스) |
| 문서 | `docs/architecture/07-ai-vfx-review.md` §7, `docs/ai/vfx-catalog.md`(환경 모티프·P4 필드·체크 3줄, 9.5 KB < 12 KB), `THIRD_PARTY_LICENSES.md` |

메인 런타임(`VfxEffect` → `render::VfxEffects`)은 같은 셰이더·패킹을 쓰므로 새 필드가 게임 화면에도 그대로 적용됩니다. `engine/ai_bridge`, `engine/scene`, mesh 관련 파일은 바꾸지 않았습니다.

### 8.2 성공 기준 판정

| 기준 | 결과 | 증거 |
|---|---|---|
| 1. 검증·컴파일 시험 | **충족** | `[p4][palette]`: hex의 sRGB→선형 변환(#808080 → 0.2158), `$name@a`·`#hex@a`·선형 배열 팔레트가 같은 배열 레시피와 동일, 정의 안 된 이름·잘못된 hex·알파 범위·팔레트 이름·배열 길이 오류가 모두 경로와 `Fix:`를 가짐. `[p4]`: 새 필드·지면·`scale`/`speed` 조절값 반영. 기존 "모든 C++ 필드가 스키마에 있음" 시험이 새 필드로도 통과 |
| 2. Vulkan 렌더 증거 | **충족** | `vfx-review --p2` 4개 샘플 모두 종료 코드 0(아래 표), 시험 `vfx-review --p2 passes the gates for the environment samples`. 스틸: 이 폴더의 `*_dark_near.png`, `*_light_combat.png` |
| 3. 효과 측정 | **충족** | `VFX P4 velocity sprites stretch along the motion`: 떨어지는 입자의 화면 높이가 정사각 대비 3배 이상, 폭은 같고 꼬리가 머리 위쪽. 마스크 4종이 `soft`와 다른 화소. `VFX P4 ground plane`: 지면 없음 → 지평선 아래 화소 다수, `die` → 변화 화소 0, `bounce` → 지평선 아래 0·위에는 남음. 모두 Vulkan 검증 오류 0 |
| 4. 기존 시험 전부 통과 | **충족(변경과 무관한 3건 제외)** | 아래 8.4 |
| 5. AI 규약 일관성 | **충족** | 카탈로그 시험(모티프 10종 모두 문서화, 예시 JSON 파싱·린트 무경고, 12 KB 상한) 통과. 새 오류 메시지는 모두 `Fix:`로 끝남 |

`vfx-review --p2`(기본 `review` 카메라) 원경 가독성 게이트 실측:

| 샘플 | far 점유(기준 0.005) | far 대비(기준 0.06) |
|---|---|---|
| `env/rain` | 0.00568 | 0.145 |
| `env/campfire_smoke` | 0.00676 | 0.137 |
| `env/embers` | 0.00562 | 0.111 |
| `env/sea_spray` | 0.00965 | 0.148 |

| 비 | 모닥불 연기 | 불씨 | 바다 물보라 |
|---|---|---|---|
| ![rain](rain_dark_near.png) | ![campfire smoke](campfire_smoke_light_combat.png) | ![embers](embers_dark_near.png) | ![sea spray](sea_spray_dark_near.png) |
| ![rain light](rain_light_combat.png) | ![campfire smoke dark](campfire_smoke_dark_near.png) | ![embers light](embers_light_combat.png) | ![sea spray light](sea_spray_light_combat.png) |

원경 게이트는 각 샘플의 `lods: ["far"]` 실루엣 레이어(굵은 빗줄기·짙은 연기·불투명 불티·짙은 물안개)로 맞췄습니다. 근·중경 레이어만으로는 원경에서 0.0003~0.0023에 그쳤습니다(작고 옅은 환경 입자의 본성). 원경 실루엣은 기존 P2 규약(`vortex_p3`의 `funnel_silhouette`)과 같은 방식입니다.

### 8.4 전체 빌드·시험

- `scripts/build.ps1 -Preset windows-msvc-debug`: `/W4 /WX` 빌드 성공(1705단계).
- ctest 641개 중 **638개 통과**. VFX 관련 시험(레시피·저작·리뷰·리뷰 시트·런타임 VFX, 신규 P4 포함)은 전부 통과.
- 이 작업 공간에서 처음 돌릴 때 스크립트 시험 31개가 `sdk/ts/node_modules`(tsc) 미설치로 실패했고, `sdk/ts`에서 `npm ci` 후 재실행해 전부 통과했습니다(환경 준비 문제, 코드 무관).
- 남은 실패 3건은 이 변경과 무관합니다.
  - #39 `RHI texture initialState, odd buffer upload, command validation, and multi-frame GC`: SIGSEGV가 재현됩니다. `yr_rhi_tests`는 `yr::core`·`yr::platform`·`yr::rhi`·`yr::asset`만 링크하며 이 PR은 그 대상을 하나도 바꾸지 않았습니다.
  - #490 스트리밍 셀 커밋 < 3 ms(실측 7.69, 재실행 3.09 ms), #608 지형 G-Buffer < 2 ms(실측 2.39~2.63 ms): 시간 예산 시험입니다. 측정 중 같은 GPU(RTX 3070 Laptop)를 배경화면 렌더러(43%)와 FormFrame P1 워커의 `yr_runtime_tests`가 함께 쓰고 있었습니다. 두 시험 모두 `VfxEffect`가 없어 VFX 패스가 등록되지 않는 경로입니다.

### 8.3 남은 한계·다음 단계

- 지면은 수평 평면 하나(지형 높이 없음), 착지 지점 자식 입자 없음(땅 튐은 별도 `spray` 레이어 근사), 카메라 추종 비 볼륨 없음 → 비가 `bounds` 상자 모양으로 보입니다. 게임에서는 카메라 위치에 이펙트를 붙이는 런타임 쪽 작업(L4)이 필요합니다.
- 보류 항목(3절): 재질 노드 그래프 컴파일, 스타일 확장(후처리·텍스처), 뼈 부착, 스크린샷 → `palette` 추출 CLI.
- 레시피 파일 앞에 UTF-8 BOM이 있으면 JSON 파싱이 실패합니다(이번 작업 이전부터의 동작). PowerShell 5.1 `Set-Content -Encoding utf8`이 BOM을 붙이므로 AI가 레시피를 쓸 때 주의가 필요합니다.
- 시각 품질(미적 타당성)은 사람이 검수하지 않았고 게이트·측정 시험만 통과했습니다.
