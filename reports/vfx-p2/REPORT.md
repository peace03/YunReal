# AI VFX 2단계 — VFX 품질 바닥·메인 연동 보고서

- 작성일: 2026-12-05
- 브랜치: `peace03/vfx-p2` (기준 main `a6c56a9`). main 병합·push는 하지 않았습니다.
- 범위: VFX 모듈(`engine/render/vfx`, VFX 공개 헤더 2개, `shaders/vfx/vfx_review.slang`)과 리뷰 CLI(`apps/yunreal_cli/src/vfx_review_sheet.*`, `main.cpp` 도움말 1줄)만 바꿨습니다. 공유 렌더(RHI 블렌드, 메인 그래프, 투명 패스, 런타임·ECS)는 건드리지 않았습니다.
- 기능 플래그: `VfxReviewDesc::quality_floor` / `yunreal_cli vfx-review --p2`. 기본값은 꺼짐입니다.

## 0. 요약

| 단계 | 커밋 | 결과 |
|---|---|---|
| 1. 깊이 배경 + 겹침 테스트 씬 | `a32ca38` | 불투명 씬(지면 + 기둥)이 뷰 거리를 쓰고, 입자는 셰이더에서 깊이 비교됩니다. 겹침 씬은 레시피 + 프로브 이펙트 + 기둥을 8방향으로 렌더합니다 |
| 2. 이펙트 안·이펙트 간 정렬 | `6493329` | CPU 정렬. 이펙트는 `sort_priority` → 바운드 중심 깊이 순, 이펙트 안에서는 모든 레이어를 뒤→앞으로 정렬합니다 |
| 3. 줌별 LOD | `88c7c3f` | 레이어 `lods`, 투영 크기로 near/combat/far를 고릅니다. `vortex_p2`는 far에서 실루엣 레이어로 바뀝니다 |
| 4. 최소 줌 가독성 게이트 | `7b9fdbf` | far 스틸 16장의 점유율·대비를 잽니다. 기준 미달이면 hint와 함께 **종료 코드 2**를 냅니다. vortex(P1)는 실패, vortex_p2는 통과합니다 |
| 5. 예산·확장성 단계 | `c4c21a2` | `budget{low,medium,high}`, 레이어 `min_tier`, `--tier`, 단계별 비용 |
| 6. 소프트·조명·발광 | `5089d89` | 소프트 파티클, 고정 태양 + 앰비언트 wrap 조명, 조명 뒤 HDR 발광 |

- **기존 경로 비트 동일**: `vortex.yun.vfx.json`의 P1 리뷰 시트(스틸 48 + 프레임 75 + 시트·GIF·review.json, 126개 파일)를 변경 전 빌드로 해시해 두었습니다. 단계마다 플래그를 끈 출력이 **126개 모두 sha256 동일**했습니다. GPU 시간이 들어가는 `gpu_cost.json`은 비교에서 뺐습니다.
- **ctest**: 486개 중 485개 통과(아래 5절). 실패 1개는 VFX와 무관한 스트리밍 타이밍 테스트로, 단독 재실행 3/3 통과했습니다. 프로젝트 컴파일 경고는 0건입니다.

## 1. 단계별 결과와 전후 비교

리뷰 시트 전체: [P1 vortex](img/sheet_vortex_p1.png), [P2 vortex_p2 high](img/sheet_vortex_p2_high.png), [P2 겹침 시트](img/overlap_sheet_p2_high.png). 이미지는 전부 절반 크기로 줄였습니다.

### 1.1 깊이 배경과 겹침 테스트 씬

![P1 대 P2 깊이 씬](img/01_depth_scene.png)

- `cs_scene`이 P1 배경(하늘 그라디언트 + 지면 그리드)을 같은 색으로 그리고, 지면(y=0)과 선택적 박스 가림막을 불투명으로 다룹니다. 이 둘의 **뷰 거리**를 `R32_FLOAT`에 씁니다.
- 입자 프래그먼트는 이 값을 SRV로 읽어 직접 비교합니다(`fs_draw_p2`). 깊이 첨부를 쓰지 않으므로, 메인 렌더러로 옮길 때 `depth`를 첨부와 SRV로 동시에 바인딩하는 문제를 피합니다(착수 판단 자료 1.2절 '소프트 파티클').
- 겹침 테스트 씬(`overlap/`, `overlap_sheet.png`)의 구성
  - 리뷰 대상 레시피
  - 프로브 이펙트(자홍색 알파 구름, 이펙트 부피 안쪽에 반쯤 걸침)
  - 불투명 기둥(이펙트를 관통)
  - 시점: near 줌 × 8방향
- 검증(단위 테스트): 벽 뒤의 입자 구름은 '입자 없이 그린 이미지'와 **픽셀 단위로 같습니다.** 블룸 번짐도 없습니다. 벽이 없으면 100픽셀 이상 달라집니다.

### 1.2 정렬

![정렬 전후 (겹침 씬)](img/01_02_overlap_sort.png)

- 윗줄(1단계, 정렬 없음): 프로브가 레시피 뒤에 등록돼 있어 **어느 방향에서 보든 깔때기 위에 그려집니다.** yaw 225·270에서는 프로브가 뒤에 있는데도 앞에 보입니다.
- 아랫줄(2단계): yaw 225·270에서 프로브가 깔때기 뒤로 들어가고, yaw 0·135에서는 앞에 남습니다.
- 규칙
  - 이펙트 간: `sort_priority`가 낮은 이펙트를 먼저 그립니다. 같으면 바운드 중심의 뷰 깊이가 먼 것부터 그리고, 그다음은 인덱스 순입니다.
  - 이펙트 안: `sort: "depth"`(기본)면 모든 레이어의 살아 있는 스프라이트와 리본(머리 위치 기준)을 뒤→앞으로 안정 정렬합니다. `"none"`이면 P1의 슬롯 순서입니다.
  - 죽은 입자와 태어나지 않은 입자는 그리기 목록에서 빠집니다.
- 검증(단위 테스트): 빨강(앞)·파랑(뒤) 두 이펙트
  - P1은 등록 순서 때문에 파랑이 덮습니다.
  - P2는 앞에서 보면 빨강, 뒤에서 보면 파랑이 위에 옵니다.
  - `sort_priority`를 주면 거리와 상관없이 그 이펙트가 위에 옵니다.

### 1.3 줌별 LOD

![LOD 단계](img/03_lod_levels.png)

- 투영 크기 s = 바운드 반경 / (거리 × tan(fov/2))로 단계를 고릅니다. s ≥ 0.55면 near, s ≥ 0.28이면 combat, 그보다 작으면 far입니다.
- 리뷰 카메라의 s는 near 0.79, combat 0.39, far 0.20이라 정확히 한 단계씩 들어갑니다.
- `vortex_p2`의 `review.json` `lods` 기록
  - near·combat: funnel + bands + dust
  - far: funnel_silhouette + bands

### 1.4 최소 줌 가독성 게이트

![far 줌 가독성](img/03_04_far_lod_gate.png)

- 측정: far 줌 스틸 16장(배경 2 × 방향 8)마다 같은 카메라로 '입자 없이' 한 번 더 렌더해 비교합니다.
  - 점유율: 어느 채널이든 8/255 이상 바뀐 픽셀의 비율
  - 대비: 그 픽셀들의 평균 |휘도 차|
- 가장 나쁜 스틸이 `readability.min_far_coverage`(기본 0.005)나 `min_far_contrast`(기본 0.06)에 못 미치면 실패입니다. 그러면 `gates[].hint`에 고칠 방법을 적고 **종료 코드 2**를 냅니다. 시트는 실패해도 씁니다.

| 레시피 (--p2, high) | far 점유율(최악) | far 대비(최악) | 종료 코드 |
|---|---|---|---|
| vortex (P1 레시피) | 0.0019 | 0.048 | **2** |
| vortex_p2 | 0.0071 | 0.081 | 0 |

- **기준값을 바꾼 이유**: 설계의 '최소 줌 점유 2%'를 그대로 쓰지 않았습니다. 리뷰 far 카메라는 바운드 구 전체를 화면의 약 1.7%로 맞추므로, 리뷰 카메라 기준으로 2%는 원리상 넘을 수 없습니다. 2%는 게임 카메라 프로필(P3, 탑다운·RTS)의 기준값으로 남겼습니다.

### 1.5 예산·확장성 단계

![단계별 near 컷](img/05_tiers.png)

- `apply_vfx_tier` 처리 순서
  1. `min_tier` 미만 레이어를 뺍니다.
  2. 개수에 0.25 / 0.5 / 1.0배를 곱합니다.
  3. 단계 상한(`budget`)을 넘으면 모든 레이어를 같은 비율로 줄입니다.
- high 단계에서 상한 안이면 레시피가 그대로입니다.
- `vortex_p2` 설정과 결과
  - 설정: `budget {low 600, medium 4096, high 16384}`, dust `min_tier: medium`
  - 입자 수: low 599, medium 2018, high 4036
- **low는 가독성 게이트에 실패합니다**(점유 0.0046, 대비 0.058, 종료 코드 2). 개수를 줄이면 밀도가 떨어지는데, 이를 보상하지 않기 때문입니다. 게이트가 '저사양에서 안 읽힘'을 잡아낸 사례이기도 합니다. 크기·알파 보상은 아래 '한계'에 적었습니다.

### 1.6 소프트·조명·발광

![셰이딩 전후](img/06_soft_lit.png)

- `soft`(기본 0.15m): 씬 깊이까지 남은 거리로 알파를 줄입니다. dust가 지면에 닿는 경계가 부드러워졌습니다(왼쪽 아래 대 왼쪽 위).
- `lit`(0..1): 고정 태양 + 앰비언트로 조명합니다.
  - 어두운 배경은 달빛, 밝은 배경은 흐린 낮입니다.
  - 법선은 스프라이트가 구 임포스터, 리본이 카메라 방향이고, wrap 조명을 씁니다.
  - dust(lit=1)는 달빛 아래서 어두워지고, 낮 배경에서는 밝아집니다.
- `emissive`: 조명 뒤에 HDR 발광(색 × emissive)을 더해 리뷰 블룸이 받게 합니다.
- 검증(단위 테스트): 소프트를 켜면 밝기 합이 줄고, 어두운 배경의 lit 레이어는 unlit보다 어둡고, emissive는 밝기를 올립니다.

## 2. 비용 (ms)

- 측정 조건: debug 빌드, 1600×900, 9회 중앙값을 4회 반복한 값의 중앙값입니다. GPU는 다른 프로세스와 공유 중이었습니다.
- 처음 몇 번은 GPU 클럭이 오르기 전이라 3~10배 느리게 나왔고, 이 값은 버렸습니다.
- `vfx_ms`는 `vfx_simulate`(1스텝)와 `vfx_draw`를 더한 값입니다.

| 경로 | 입자 | simulate | draw | 배경(씬) | vfx_ms | 정렬 CPU(ms/렌더) |
|---|---|---|---|---|---|---|
| P1 vortex (변경 전 빌드) | 3136 | 0.0068 | 0.0198 | 0.0287 | 0.0266 | — |
| P1 vortex (이 브랜치, 플래그 끔) | 3136 | 0.0066 | 0.0208 | 0.0288 | 0.0275 | — |
| P2 vortex | 3136 | 0.0067 | 0.0241 | 0.0354 | 0.0308 | 1.99 |
| P2 vortex_p2 high | 4036 | 0.0068 | 0.0247 | 0.0355 | 0.0315 | 1.90 |
| P2 vortex_p2 medium | 2018 | | | | 0.0249 | 0.90 |
| P2 vortex_p2 low | 599 | | | | 0.0195 | 0.28 |

- 단계별 GPU 예산(0.15 / 0.3 / 0.5ms)은 모두 안에 들어옵니다(`gpu_cost.json` `tiers[].within_budget`).
- 깊이 씬 패스는 배경보다 약 +0.007ms, 깊이 비교 그리기는 약 +0.004ms 더 듭니다.
- **정렬 CPU 시간이 GPU 비용보다 훨씬 큽니다.** 3~4천 입자에 약 2ms입니다(debug STL 기준). 여기에 매 렌더 상태 버퍼를 읽어 오는 `wait_idle`이 더해집니다. 리뷰 CLI에는 문제가 없지만, 게임 프레임에는 그대로 쓰면 안 됩니다(4절).
- 리뷰 시트 한 장 생성 시간(스틸 48 + 프레임 75 + 비용): P1 약 8.0초, P2 약 8.1~9.3초. P2는 far 배경 렌더 16장, 겹침 씬 8장, 단계별 비용 3회가 추가됩니다.

## 3. 바뀐 인터페이스

- `vfx_recipe.hpp`와 `schemas/yun.vfx.schema.json`(새 필드는 모두 기본값이 있고, P1 렌더러는 읽지 않습니다)
  - 레시피: `sort`, `sort_priority`, `readability{min_far_coverage, min_far_contrast}`, `budget{low, medium, high}`
  - 레이어: `lods`, `min_tier`, `soft`, `lit`, `emissive`
  - 함수: `VfxTier`, `parse_vfx_tier`, `apply_vfx_tier`, `vfx_lod_for_screen_fraction`, `vfx_layer_in_lod`
- `vfx_review_renderer.hpp`
  - `VfxReviewDesc{quality_floor, occluder, occluder_min/max}`, `VfxEffectPlacement`
  - 여러 이펙트용 `initialize` 오버로드, `render(..., bool particles = true)`, `last_sort_ms()`, `vfx_select_lod`
  - 이 두 헤더는 P1이 만든 VFX 전용 공개 헤더입니다. 다른 모듈은 include하지 않습니다.
- CLI
  - `vfx-review ... --p2 [--tier low|medium|high]`
  - 종료 코드: 0 성공, 1 오류, 2 게이트 실패
  - `review.json`에 `quality_floor`(겹침 스틸, LOD, far 가독성, 게이트, 단계, 입자 수)가 추가됩니다. `gpu_cost.json`에는 `sort_cpu_ms`와 `tiers`가 추가됩니다. 둘 다 `--p2`일 때만 쓰므로 P1 출력 바이트는 그대로입니다.
- 새 샘플: `samples/vfx/vortex_p2.yun.vfx.json`
- 새 테스트(Catch2 7건, `[p2]` 태그): 깊이 가림, 이펙트 간 정렬과 우선순위, LOD 레이어 전환, 레시피 LOD·단계 함수 2건, CLI 게이트 종료 코드, 소프트·조명·발광

## 4. 한계와 다음 묶음(RHI 블렌드·메인 연동)에 필요한 것

**이번 묶음의 한계**

1. **게이트는 '형태'를 재지 않습니다.**
   - far 실루엣은 점유와 대비를 통과하지만, 그림 1.4처럼 깔때기보다 구름 덩어리에 가깝게 읽힙니다.
   - P1 vortex는 형태는 오히려 읽히는데 크기가 작아 실패합니다.
   - 형태 가독성에는 실루엣 IoU(near를 축소한 마스크와 far 마스크 비교) 같은 지표나 P4 비전 크리틱이 필요합니다.
2. **LOD 전환은 즉시 바뀝니다.**
   - 경계(s = 0.55, 0.28)에서 레이어가 한 번에 켜지고 꺼집니다. 이력(히스테리시스)과 교차 페이드가 없습니다.
   - 리뷰 시트는 정지 줌이라 드러나지 않지만, 게임 줌 연출에서는 팝이 보입니다.
3. **단계 감쇠는 개수만 줄입니다.**
   - 밀도를 보상하지 않습니다(크기 × √(1/scale), 알파 보정 등). 그래서 low가 게이트에 실패합니다.
   - 보상을 기본으로 할지, 레시피 옵션으로 둘지 결정이 필요합니다.
4. **겹침 테스트는 정확한 자동 '순서 게이트'가 아닙니다.**
   - 깊이 가림과 이펙트 간 순서는 단위 테스트로 픽셀 정확하게 검증했습니다.
   - CLI의 겹침 시트는 사람이나 비전 크리틱이 보는 용도입니다.
   - 임의의 레시피에 쓸 수 있는 정량 순서 지표는 아직 없습니다.
5. **`measure_overdraw`는 P1 그리기 경로를 씁니다.** LOD·정렬 목록을 쓰지 않아 실루엣 레이어까지 셉니다. 그래서 vortex_p2 combat 오버드로가 33.6처럼 과대하게 나옵니다.
6. **정렬은 CPU에서 합니다.** 상태를 읽어 오는 데 `wait_idle`이 필요하고 약 2ms가 듭니다. 결정적이라 리뷰용으로는 맞지만, 런타임용이 아닙니다.
7. **가산 블렌드는 여전히 P1 흉내입니다**(알파 1/256). 정렬하면 가산 레이어도 순서가 고정되지만, 진짜 가산이나 프리멀티가 아닙니다.

**다음 묶음에서 필요한 것**

- **B1 RHI 블렌드 enum**(PM 잠금 해제 필요)
  - `GraphicsPipelineDesc`에 블렌드 모드를 추가합니다(기본값 = 지금 SrcAlpha/InvSrcAlpha).
  - 들어오면 `fs_draw_p2`의 1/256 우회를 진짜 가산·프리멀티로 바꿉니다. P2 경로만 바꾸면 되므로 P1 비트 동일은 유지됩니다.
- **B2 메인 연동**
  - GPU 정렬: 같은 키(`build_draw_order`의 효과 순서 → 입자 깊이)로 컴퓨트 비토닉 정렬을 짭니다. 이펙트 간 순서는 CPU에서 이펙트 단위로만 정하면 충분합니다.
  - 메인 `depth`를 SRV로 읽는 소프트·가림: 리뷰 렌더러와 같은 '셰이더 비교' 방식입니다. 메인 깊이는 거리가 아니라 reversed-Z 값이므로 선형화가 필요합니다.
  - 조명: 고정 태양·앰비언트 대신 런타임 `lights`의 태양과 `current_ibl()` 앰비언트를 씁니다.
  - LOD·단계: `vfx_select_lod`, `apply_vfx_tier`를 그대로 씁니다. 엔진 전역 품질 단계가 생기면 `VfxTier` 매핑만 추가합니다.
  - 확인할 것: 런타임 `hdr_lit`, `taa` 앞 합성 비트 동일 테스트, 씬 활성화 사전 컴파일, Walking Sim 12시점 전후 캡처(착수 판단 자료 4절).

## 5. 검증 기록

- `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`
  - 1회차: 486개 중 435개 통과. 실패 51건은 모두 스크립트·QuickJS·플레이테스트 테스트입니다. 원인은 새 워크트리에 `sdk/ts/node_modules`가 없었기 때문입니다(`find_sdk_ts_dir` 실패). VFX 테스트는 모두 통과했습니다.
  - `sdk/ts`에서 `npm ci`(git 무시 대상)를 실행한 뒤 2회차: **486개 중 485개 통과**. 실패한 #382 `ECR-G09 streaming 11: a cell-load frame adds < 3 ms`는 7.3ms로, 머신 부하에 따른 타이밍 테스트입니다. 단독 재실행 3/3 통과했고, 이 브랜치는 스트리밍 코드를 건드리지 않았습니다.
  - 컴파일 경고 0(`/W4 /WX`).
- `yr_anim_vfx_tests "[vfx]"`: 20건, 1471개 단언 통과. 단계마다 실행했습니다.
  - 3단계 중 1회 실행에서 일부가 중단되듯 실패했습니다(단언 793개만 실행). 이어서 3회 연속 다시 돌렸을 때는 모두 통과해 재현되지 않았습니다. GPU 공유에 따른 흔들림으로 봅니다. P1 보고서에도 같은 현상이 있었습니다.
- P1 비트 동일: 단계 1~6 커밋마다 `vortex` 시트 126개 파일의 sha256이 변경 전 빌드와 같았습니다.

## 6. 두 번째 묶음 — RHI 블렌드 모드와 메인 런타임 연동

### 6.0 요약

| 커밋 | 내용 |
|---|---|
| `7267fc6` | Codex 교차 리뷰 지적 수정: 단계 감쇠가 예산을 넘지 않도록(예산 < 활성 레이어 수면 오류), 빈 가독성 측정은 게이트 실패로 처리. 테스트 2건 추가 |
| `8cffbd8` | B1: `rhi::BlendEquation {Alpha(기본), Additive, Premultiplied}` + `GraphicsPipelineDesc::blend_equation`, Vulkan(NVRHI) 계수 매핑, `[rhi][blend]` 테스트(31개 단언) |
| `a1cbe13` | B2-1: `ecs::VfxEffect {recipe, tier, enabled}` 컴포넌트, 씬 코덱(직렬화·필터), `yun.scene.schema.json`, Flecs 등록·스키마 리플렉션, 스트리밍 셀 제거 목록 |
| `9922ab0` | B2-2: `render::VfxEffects` 와 런타임 연동 — `taa` 앞 `hdr_lit` 합성, 깊이 SRV 비교(가림·소프트), 태양+IBL 조명, 프리멀티 블렌드, 정렬, 씬 활성화 사전 생성. 런타임 테스트 2건 |

- 기존 블렌드의 기본값은 `Alpha` = 이전과 같은 SrcAlpha/InvSrcAlpha(색), One/InvSrcAlpha(알파)입니다. 테스트가 기본값과 `Alpha` 결과가 같음을 픽셀 값으로 확인합니다.
- 메싱렛 파이프라인에 이미 있는 `rhi::BlendMode {Opaque, AlphaBlend}`와 이름이 겹치지 않도록 새 enum은 `BlendEquation`으로 두었습니다.

### 6.1 메인 런타임 경로

프레임 순서(실측 패스 목록): `pbr_deferred_lighting`(물·투명 포함) → `PostFx_Sky` → 볼류메트릭 포그 → **`vfx_effects_simulate` → `vfx_effects_draw`** → `PostFx_TAA` → 블룸 → 톤매핑. 블룸은 VFX 가 그린 HDR 을 그대로 받습니다.

- **합성**: 레거시 `ParticleEmitter` 와 같은 방식(`add_pass_before("taa")`, 없으면 경고 후 끝에 추가). RGB 만 쓰고 `hdr_lit` 알파는 보존합니다.
- **깊이**: 메인 `depth`(D32, reversed-Z)를 SRV 로 읽어 `inv_view_proj` 로 장면 거리를 복원합니다(0 = 하늘). 이 거리로 가림과 소프트 파티클(`soft` m 페이드)을 셰이더에서 처리합니다. 깊이 첨부는 쓰지 않습니다.
- **조명**: 런타임 `lights.sun`(색 × lux / 30000, `pbr_transparent` 와 같은 환산)과 IBL 조도 큐브맵(`dynamic_sky` 면 `current_ibl()`)을 씁니다. 확산 = 조도 + 태양 × wrap / π.
- **블렌드**: `Premultiplied`(One / InvSrcAlpha). 알파 레이어는 (rgb·a, a), 가산 레이어는 (rgb·a, 0)을 내므로 둘이 한 번의 정렬된 드로를 공유합니다. 런타임 경로에는 P1 의 1/256 우회가 없습니다.
- **정렬**: 이펙트 간은 `sort_priority` → 경계 중심 거리, 이펙트 안은 입자 깊이(리뷰와 같은 `build_draw_order`). 상태 버퍼를 3칸 링으로 복사하고 **2프레임 전 것을 비차단으로 읽습니다**(`read_buffer`, `wait_idle` 없음). 오래된 상태이므로 죽은 입자도 목록에 남기고 버텍스 셰이더에서 퇴화시킵니다(팝 방지).
- **LOD·단계**: `vfx_select_lod`(게임 카메라 기준)와 `apply_vfx_tier`(컴포넌트의 `tier`)를 그대로 씁니다.
- **사전 생성**: 씬에 `VfxEffect` 가 하나라도 있으면(꺼져 있어도) 씬 활성화 때 셰이더 컴파일·PSO 생성과 레시피 로드·티어 적용을 끝냅니다. 프레임 스레드에서는 셰이더를 컴파일하지 않습니다. 인스턴스 집합(엔티티 id·레시피 키)이 바뀌면 버퍼만 다시 만들고 GPU 에서 리셋합니다. 위치 변화는 매 프레임 레이어 버퍼에 반영됩니다.
- **없을 때**: 켜진 `VfxEffect` 가 없으면 패스도, RDG 리소스도, 버퍼 업로드도 없습니다.

### 6.2 비트 동일 확인

| 확인 | 결과 |
|---|---|
| `VfxEffect` 없는 씬 vs 꺼진 `VfxEffect` 씬 (`[runtime][vfx]`) | 최종 이미지 바이트 동일, `vfx_effects_*` 패스 없음 |
| 레거시 `ParticleEmitter` 씬 vs 같은 씬 + 꺼진 `VfxEffect` | 바이트 동일, `particle_*` 패스는 돌고 VFX 패스는 없음 |
| 벽 뒤에 완전히 가려진 `VfxEffect` | VFX 패스는 돌지만 최종 이미지 바이트 동일(깊이 가림) |
| 보이는 `VfxEffect` | 최대 채널 차이 > 32, 변화의 80% 이상이 이펙트가 있는 왼쪽 절반 |
| 1280×720 캡처: 효과 없음 vs 꺼진 `VfxEffect` | `lit.png` 바이트 동일 |
| 리뷰 렌더러 P1(`vortex` 시트 126개 파일 sha256) | 변경 전 빌드와 동일 |
| 레거시 파티클 테스트 `[particles]` | 5건 403개 단언 통과 |

### 6.3 비용 (ms)

`yunreal_player --headless`, 1280×720, 120프레임, 디버그 빌드, 5회 중앙값. 카메라 12 m(far LOD). GPU 는 마지막 프레임의 패스 타이머입니다.

| 씬 | `vfx_effects_simulate` GPU | `vfx_effects_draw` GPU | 그려진 삼각형 | 프레임 CPU | 프레임 GPU |
|---|---|---|---|---|---|
| 효과 없음 | — | — | — | 5.42 | 1.095 |
| `vortex_p2` high | 0.0058 | 0.0240 | 7568 | 8.46 (+3.0) | 1.123 |
| `vortex_p2` low | 0.0050 | 0.0104 | 1100 | 6.25 (+0.8) | 1.107 |

- GPU 비용은 0.03 ms 안팎입니다. 레거시 파티클과 같은 자릿수입니다.
- CPU 증가분 대부분은 매 프레임 정렬 목록을 다시 만드는 비용과 레이어 재패킹입니다(디버그 빌드, high 16k 슬롯). 릴리스 빌드에서는 크게 줄겠지만, 입자 수에 비례하므로 GPU 정렬로 옮기는 것이 다음 할 일입니다(6.6).

### 6.4 캡처

![런타임 VFX: 효과 없음 / high / low](img/07_runtime_vfx.png)

*그림 6.1 — 메인 런타임(`yunreal_player`) 1280×720, 왼쪽부터 효과 없음, `vortex_p2` high, low. 바닥 먼지는 태양·IBL 로 조명되고 소프트 파티클로 바닥과 부드럽게 만납니다.*

![런타임 VFX 확대](img/08_runtime_vfx_crop.png)

*그림 6.2 — high 확대. 깔때기·먼지·파편 리본이 한 번의 정렬된 프리멀티 드로로 합성되고, TAA·블룸·톤매핑을 거칩니다.*

### 6.5 바뀐 공유 파일과 셰이더

VFX 모듈·리뷰 CLI 밖에서 바뀐 파일입니다.

| 영역 | 파일 | 변경 |
|---|---|---|
| RHI 공개 헤더(PM 잠금 해제분) | `engine/rhi/include/yunreal/rhi/rhi_types.hpp` | `BlendEquation` enum, `GraphicsPipelineDesc::blend_equation`(기본 `Alpha`) |
| RHI Vulkan | `engine/rhi/src/rhi_device_vk.cpp` | 블렌드 계수 매핑(기본 경로는 이전과 같은 계수) |
| ECS | `engine/ecs/include/yunreal/ecs/components.hpp`, `scene_codec.hpp`, `src/scene_codec.cpp`, `src/world.cpp` | `VfxEffect` 컴포넌트·코덱·등록 |
| 스키마 | `schemas/yun.scene.schema.json` | `VfxEffect` 절 |
| 런타임 | `engine/runtime/src/runtime_internal.hpp`, `runtime_frame.cpp`, `runtime_sim.cpp`, `runtime_renderer.cpp`, `runtime_streaming_cells.cpp` | 사전 생성·프레임 등록·해제·스트리밍 제거 목록 |
| 테스트 | `tests/unit/rhi/test_rhi.cpp`, `tests/unit/runtime/test_runtime_vfx.cpp`(새 파일), `tests/unit/runtime/CMakeLists.txt` | |

- 셰이더: `shaders/vfx/vfx_review.slang` 에 `fs_draw_main` 과 바인딩 13(조도 큐브)·14(샘플러)를 **추가만** 했습니다. 기존 엔트리는 그대로이고 P1 SPIR-V 결과도 같습니다(시트 해시 동일). PBR·PostFX 셰이더와 렌더 그래프 JSON 은 바꾸지 않았습니다.
- VFX 모듈 안: `vfx_effects.hpp/.cpp`(새 파일), `resolve_shader_dir` 공개, `build_draw_order(..., include_dead)` 인자 추가(기본값 = 이전 동작).

### 6.6 한계

1. **CPU 정렬**: 2프레임 늦은 상태로 정렬합니다. 빠르게 움직이는 입자는 순서가 잠깐 틀릴 수 있습니다. CPU 비용은 입자 수에 비례합니다(디버그 high +3 ms). GPU 비토닉 정렬이 다음 단계입니다.
2. **레이어 상한**: 한 프레임의 모든 `VfxEffect` 를 합쳐 `kVfxMaxLayers`(16) 레이어와 `kVfxMaxSlots` 입자까지만 그립니다. 넘는 이펙트는 경고 한 번 뒤 건너뜁니다. 정렬용 레이어 마스크가 `u32` 이기도 합니다. 여러 이펙트를 동시에 쓰는 게임 씬에는 이펙트별 패킹(드로 여러 번)이나 64비트 이상 마스크가 필요합니다.
3. **시드 공유**: 모든 인스턴스가 첫 이펙트의 `seed` 를 씁니다(리뷰 렌더러와 같음). 같은 레시피를 두 곳에 두면 무늬가 같아집니다. 엔티티 id 를 시드에 섞는 것은 작은 변경입니다.
4. **포그·대기 원근 미적용**: VFX 는 볼류메트릭 포그 **뒤에** 합성되므로 먼 이펙트가 안개에 잠기지 않습니다.
5. **인스턴스 집합이 바뀌면 리셋**: 켜고 끄거나 레시피·티어를 바꾸면 그 프레임에 `wait_idle` 한 번과 버퍼 재생성이 일어나고 모든 효과가 처음부터 다시 시작합니다.
6. **씬 활성화 뒤 추가된 컴포넌트**: 런타임에 처음 추가되면 그 프레임에서 파이프라인을 만듭니다(이때만 셰이더 컴파일). 레시피 핫 리로드는 없습니다.
7. **리뷰 렌더러 P2 는 아직 1/256 가산 우회를 씁니다.** 런타임과 셰이딩이 조금 다릅니다. `draw_p2` 를 `Premultiplied` PSO 로 바꾸는 것은 P2 결과만 바꾸는 작은 후속 작업입니다.

### 6.7 투명·물과의 순서와 OIT — 필요한 변경과 규모 (이번에 구현하지 않음)

**지금 동작**: 물과 `transparent_forward` 는 `pbr_deferred_lighting` 패스 **안에서** 그려지고, VFX 는 그 뒤(하늘·포그 다음)에 그려집니다.

- 바다(`WaterSurface`)는 표면 깊이를 기록하므로 수면 아래 VFX 는 가려집니다. 수면 너머로 비쳐 보이는 굴절은 없습니다.
- 유리 같은 투명 메시는 깊이를 기록하지 않으므로, **유리 뒤의 VFX 가 유리 앞에 그려집니다**(유리 색·굴절을 무시하고 덮음).
- VFX 끼리의 순서는 맞습니다(6.1 정렬).

| 단계 | 필요한 변경 | 규모(추정) |
|---|---|---|
| A. 객체 단위 정렬 합성 | `render_transparent` 가 투명 드로와 VFX 이펙트 드로를 한 목록으로 받아 카메라 거리로 정렬해 번갈아 그립니다. `VfxEffects` 는 이펙트별 드로 범위(정렬 목록 오프셋·길이)를 내보내고 `PbrPipeline` 에 콜백으로 넘깁니다. VFX 그리기를 `deferred_lighting` 안으로 옮기므로 포그는 VFX 에 셰이더로 적용해야 합니다. | 공유 PBR 3~4파일(`pbr_rdg.cpp`, `pbr_transparent.cpp`, `pbr_passes.hpp`, 런타임 연동) + VFX 1파일, 약 300~400줄. 새 렌더 타깃 없음. GPU 비용 변화 거의 없음 |
| B. 포그·대기 원근 | VFX 셰이더가 포그 적분 볼륨(froxel)과 대기 원근 LUT 를 SRV 로 읽어 투과율·산란을 곱합니다. | VFX 셰이더 + `PostFxPipeline` 공개 접근자 1~2개, 약 100줄 |
| C. 가중 블렌드 OIT(WBOIT) | 투명·VFX 를 누적(RGBA16F)과 노출도(R16F) 두 타깃에 순서 없이 그리고 합성 패스 하나를 추가합니다. `transparent_forward.slang`, `fs_draw_main`, 물의 반투명 부분 출력이 모두 바뀝니다. 정렬은 필요 없어지지만 가산 레이어와 매우 진한 연기에서 색이 흐려지는 WBOIT 특유의 오차가 생기므로, 품질 바닥 기준을 다시 재야 합니다. | 공유 PBR·PostFX·RHI 그래프 5~7파일, 약 600~900줄, 셰이더 3개. 1080p 기준 타깃 약 20 MB, GPU 0.3~0.5 ms 추가(추정) |
| D. 물과 VFX 굴절 | 물 셰이더가 굴절 샘플에 VFX 를 포함하려면 VFX 를 물보다 먼저 그리고 장면 색 복사본을 다시 떠야 합니다. | 물 패스 구조 변경, 중~대 |

권장 순서는 **A → B** 입니다(작고, 공유 렌더 변경이 한정적이며, 정렬이 이미 있으므로 품질 손해가 없음). OIT(C)는 투명 객체가 많은 씬이 실제로 생겨 A 의 객체 단위 정렬이 깨질 때 판단합니다.

### 6.8 검증 기록

- `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`(커밋 `9922ab0` 기준): **491개 중 491개 통과**, 컴파일 경고 0(`/W4 /WX`).
- `yr_rhi_tests "[blend]"`: 31개 단언 통과. `yr_runtime_tests "[vfx]"`: 2건 99개 단언 통과. `"[particles]"`: 5건 403개 단언 통과.
- 리뷰 렌더러 P1 비트 동일: `vortex` 시트 126개 파일 sha256 이 변경 전 빌드와 같음.

## 7. 세 번째 묶음 — 리뷰 반영과 투명·물과의 순서

### 7.1 리뷰 수정 (`99201c5`)

| 지적 | 처리 |
|---|---|
| M1 순회 순서 | `register_with_rdg` 가 인스턴스를 엔티티 id 순으로 정렬한 뒤 집합 비교·상한 선택을 합니다. 테스트: 두 이펙트 중 하나에 무관한 태그를 붙여 flecs 순회 순서를 바꿔도 최종 이미지가 바이트 동일합니다. 정렬을 빼면 이 테스트가 실패함을 확인했습니다. |
| m1 조도 큐브맵 없음·버퍼 생성 실패 | 프레임을 실패시키지 않고 경고 한 번 뒤 건너뜁니다. 실패한 인스턴스 집합은 기억해 두고, 집합이 바뀔 때까지 다시 시도하지 않습니다. |
| m2 껐다 켜기·씬 전환 | 켜진 이펙트가 없으면 버퍼를 해제하고(`release_effects`), 다시 켜면 처음부터 시작합니다. 테스트: 켜기→끄기(32프레임)→켜기가, 처음부터 꺼 두었다 켠 경우와 최대 채널 차이 2 이내입니다. 씬 활성화 때도 해제합니다. |
| m4 매 프레임 파일 stat | 레시피 캐시 키를 컴포넌트 문자열(`recipe|tier`)로 바꿔, 처음 한 번만 경로를 해석합니다. 캐시는 씬마다 비웁니다. |
| m7 NaN | 위치가 유한하지 않은 인스턴스는 건너뜁니다. 테스트: 위치를 NaN 으로 바꿔도 프레임이 계속 그려지고 VFX 패스는 없습니다. |
| m3 경고 문구 | 건너뛴 개수, 공유 상한(레이어·입자), 선택 기준(엔티티 id 순)을 적습니다. |
| Codex '실행 중 추가 시 초기화 재시도 누락' | 코드로 확인했습니다. 런타임 중 추가된 `VfxEffect` 는 첫 프레임에 `ensure_vfx_effects()` 로 초기화되므로 그 경로는 정상입니다. 다만 한 번 실패하면 `vfx_failed` 가 GPU 종료 전까지 남아 **다음 씬에서도 다시 시도하지 않는** 결함이 있었습니다. 씬 활성화 때 이 표시를 지워 씬마다 한 번 다시 시도하게 고쳤습니다. |
| Codex '공유 버퍼 덮어쓰기' | 심층 리뷰 결론(업로드 큐 순서상 문제없음)대로 바꾸지 않았습니다. |

### 7.2 투명·물과의 순서: 객체 단위 정렬 합성 (`934b411`)

6.7 에서 권장한 A안입니다. WBOIT 는 하지 않았습니다.

- **방식**: 켜진 `VfxEffect` 가 있으면, 가장 먼 이펙트(경계 중심)보다 **가까운** 투명 메시를 `deferred_lighting` 에서 빼고(`PbrPipeline::set_late_transparent_cutoff`), `vfx_effects_draw` 패스 안에서 이펙트와 거리순으로 번갈아 그립니다. 이펙트 앞에서는 그보다 먼 투명 메시를 먼저 그리고, 마지막 이펙트 뒤에 나머지를 그립니다. 이펙트끼리의 순서(`sort_priority` → 거리)는 그대로입니다.
- **투명 메시**: 같은 `render_transparent` 를 거리 창(`PbrTransparentRange{near_sq, far_sq, water}`)으로 부릅니다. 그릴 때마다 `hdr_lit` 스냅샷을 다시 뜨므로, 유리는 **자기 뒤의 이펙트를 굴절·흡수**합니다.
- **물**: 바다는 늘 가장 먼 투명 층이고 표면 깊이를 쓰므로 계속 `deferred_lighting` 에서 먼저 그립니다. 수면 아래 이펙트는 깊이로 가려지고, 수면 위 이펙트는 물 위에 그려집니다.
- **안전장치**: 이펙트가 끝내 등록되지 않으면(조도 큐브맵 없음 등) 빼 둔 투명 메시는 `late_transparent` 패스(`taa` 앞)에서 그대로 그립니다. 사라지지 않습니다.
- **효과가 없을 때**: 기준 거리 0 = `render_transparent` 기본 창 = 이전과 같은 그리기 목록. 새 패스·자원이 없습니다.

### 7.3 비트 동일과 순서 확인

| 확인 | 결과 |
|---|---|
| 유리 2장 + 바다 씬, `VfxEffect` 없음: 변경 전 빌드 vs 변경 후 (`yunreal_player`, 640×400) | `lit.png` 바이트 동일, 패스 목록 26개 동일 |
| 같은 씬 + 꺼진 `VfxEffect`: 변경 전 vs 변경 후 | 바이트 동일, 패스 목록 동일 |
| 런타임 테스트 `glass and water render bit-identically without an enabled VfxEffect` | 패스 이름 목록과 최종 이미지가 바이트 동일, `late_transparent` 없음 |
| 런타임 테스트 `effects and glass composite in object order` | 짙은 유리 **뒤** 이펙트의 이미지 변화 최대 47, 유리 **앞** 이펙트 245(이전 코드는 둘 다 이펙트가 위에 그려져 같은 크기) |
| PBR·물·투명 기존 테스트 | 전체 ctest 에 포함되어 통과(7.6) |

![투명 순서 전후](img/09_transparent_order.png)

*그림 7.1 — 왼쪽 변경 전, 오른쪽 변경 후. 1행: 짙은 유리 뒤의 이펙트가 이전에는 유리 위로 그려졌고, 이제는 가려집니다. 2행: 유리 앞의 이펙트는 그대로입니다. 3행: 맑은 초록 유리 뒤 이펙트가 이제 초록으로 물들고 굴절되며, 바다와 먼 유리는 그대로입니다.*

### 7.4 비용 (ms)

1280×720, 60프레임, 디버그 빌드, 5회 중앙값. 맑은 유리 + 짙은 유리 + 바다 + 공 이펙트 1개.

| 씬 | `pbr_deferred_lighting` | `vfx_effects_draw`(늦은 유리 포함) | 프레임 GPU | 프레임 CPU |
|---|---|---|---|---|
| 이펙트 없음 | 0.162 | — | 1.063 | 5.62 |
| 이펙트 있음(유리 1장이 늦게 그려짐) | 0.177 | 0.013 | 1.196 | 7.19 |

- 늦게 그려지는 투명 메시마다 `hdr_lit` 복사가 한 번 더 생깁니다(이펙트 사이에 낀 묶음마다 1회). 1080p 기준 RGBA16F 복사 1회 ≈ 16 MB 대역폭입니다.
- 이펙트마다 렌더 패스를 따로 여닫습니다(투명 메시가 있을 때만). 이펙트 수가 적은 지금 규모에서는 측정 오차 안입니다.
- CPU 증가분은 대부분 6.3 의 정렬 목록 재구성이고, 늦은 투명 목록 복사(투명 드로만)는 작습니다.

### 7.5 남은 한계

1. **늦게 그린 유리에는 포그·대기 원근이 없습니다.** 이펙트가 있으면 그보다 가까운 유리는 포그 뒤에 그려집니다. 짧은 거리에서는 차이가 작지만 먼 유리에서는 보일 수 있습니다(6.7-B 를 하면 같이 풀립니다).
2. **하늘 앞 유리(기존 결함, 이번에 발견)**: `deferred_lighting` 안의 투명 메시는 깊이를 쓰지 않아, 뒤가 하늘인 부분을 `PostFx_Sky` 가 덮어 지웁니다(탐색 캡처에서 하늘 앞 유리 윗부분이 사라지는 것을 확인). 이 브랜치가 만든 문제가 아니고 고치지 않았습니다. 늦게 그려지는 유리는 이 영향을 받지 않으므로, 이펙트를 켜고 끄면 하늘 앞 유리 모양이 달라집니다. 수정은 하늘 패스가 투명 커버리지 마스크를 보거나 투명을 하늘 뒤로 옮기는 것으로, 공유 PBR·PostFX 변경입니다.
3. **객체 단위**: 정렬 단위가 '이펙트 하나'와 '투명 드로 하나'입니다. 큰 이펙트가 유리를 관통하거나 서로 맞물리면 픽셀 단위로는 틀립니다(OIT 가 필요한 경우).
4. **인스턴싱된 투명 드로**는 첫 인스턴스 위치 하나로 정렬됩니다(기존 동작).
5. **물 굴절 속 이펙트**: 물이 먼저 그려지므로 수면 아래 이펙트는 수면을 통해 비치지 않습니다(6.7-D).
6. 6.6 의 1·2·3·4·7 항(CPU 정렬, 16레이어 상한, 시드 공유, 포그, 리뷰 P2 우회)은 그대로입니다. 6.6-5 의 '켜고 끌 때 리셋'은 의도대로(모두 꺼지면 해제, 다시 켜면 처음부터) 맞췄습니다.
7. 리뷰 지적 중 m5·m6, m3 의 '상한 선택 정책'(지금은 엔티티 id 순으로 앞에서부터 채움), 임계값 0 경계는 이번에 코드를 바꾸지 않고 한계로 남깁니다. 선택 정책(중요도·거리 기반)은 게임 쪽 요구가 생길 때 정합니다.

### 7.6 커밋과 검증 기록

- 커밋: `99201c5`(리뷰 수정), `934b411`(객체 단위 정렬 합성), 이 보고서 커밋.
- `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`: **495개 중 495개 통과**, 컴파일 경고 0. 첫 실행은 링크 중 `vfx_review_sort.cpp.obj` 손상(LNK1236, 동시 빌드 흔적)으로 멈춰, 그 오브젝트만 지우고 다시 돌렸습니다.
- `yr_runtime_tests "[vfx]"`: 6건 통과(순회 순서 불변, 껐다 켜기, NaN, 유리·물 비트 동일, 객체 순서 포함).
- 바뀐 공유 파일: `engine/render/include/yunreal/render/pbr_passes.hpp`(`PbrTransparentRange`, `render_transparent` 기본 인자, `set_late_transparent_cutoff`), `engine/render/pbr/src/pbr_transparent.cpp`, `pbr_rdg.cpp`, `pbr_internal.hpp`, `engine/runtime/src/runtime_frame.cpp`, `runtime_sim.cpp`. 셰이더 변경은 없습니다.

## 8. 네 번째 묶음 — 마지막 리뷰 수정

### 8.1 수정 내용

| 지적 | 확인과 수정 | 커밋 |
|---|---|---|
| Major: 거리 컷오프 깜빡임 | 코드로 확인했습니다. 7.2 의 컷오프(가장 먼 이펙트까지 거리)는 매 프레임 바뀌므로, 카메라만 움직여도 같은 유리가 deferred(하늘 앞이면 소실, 포그 적용)와 late(보임, 포그 없음)를 오갔습니다. 거리 분할을 버리고, **켜진 `VfxEffect` 가 하나라도 있으면 물이 아닌 투명 메시를 모두 late 경로**에서 이펙트와 거리순으로 교차해 그립니다(`PbrPipeline::set_late_transparents(bool)` 가 `set_late_transparent_cutoff` 를 대체). 이펙트가 없거나 모두 꺼지면 `deferred_lighting` 의 투명 그리기 목록은 이전과 같습니다 | `fca2d24` |
| 정렬 키 통일(Codex Major, 심층 Minor-3) | 이펙트끼리는 시선 깊이, 이펙트와 유리는 유클리드 거리 제곱이었습니다. `build_draw_order` 의 이펙트 순서도 `vfx_effect_distance_sq`(경계 중심까지 거리 제곱)로 바꿔 한 키로 맞췄습니다. 리뷰 CLI 의 P2 경로도 같은 함수를 쓰므로, 시선 깊이와 거리 순서가 엇갈리는 이펙트 쌍(화면 가장자리)은 P2 리뷰 시트의 그리는 순서가 바뀔 수 있습니다. P1 경로는 이 함수를 쓰지 않습니다 | `3ef1d51` |
| Minor-1: late 유리 IBL | late 람다가 등록 시점의 IBL 을 캡처하던 것을, 실행 시점에 `dynamic_sky ? current_ibl() : ibl` 로 읽게 바꿨습니다(`deferred_lighting` 과 같은 방식) | `fca2d24` |
| Nit: NaN 거리 중복 | `render_transparent` 가 NaN 거리를 +inf 로 취급합니다. 거리 창은 +inf 로 끝나는 창 하나에만 들어가므로 한 번만 그려지고, 정렬 비교도 안전해집니다 | `fca2d24` |
| Nit: 주석 위치 | `PbrTransparentRange` 를 `PbrPipeline` 문서 주석 위로 옮겼습니다 | `fca2d24` |
| Minor-2: 가까운 유리가 레거시 파티클을 덮음 | 지시대로 고치지 않고 한계로 남깁니다(8.4) | — |

- late 유리 포그: 포그는 `PostFx` 의 하늘·포그 패스가 `hdr_lit` 에 적용하므로, 그 뒤에 그리는 유리에 싸게 넣으려면 투명 셰이더에 포그 상수와 계산을 넣어야 합니다(공유 셰이더 변경). 이번에는 하지 않고 한계로 남깁니다.
- 테스트 추가: `Runtime VFX: with an effect on, glass takes the late path whatever its distance` — 이펙트보다 **먼** 하늘 앞 유리가 이펙트가 켜져 있을 때 보이는지 확인합니다. 유리를 강제로 deferred 에 두면 차이 최대 0 으로 실패하는 것을 확인한 뒤 되돌렸습니다.

### 8.2 게임 화면 동일성 (12시점)

`C:\Project\Walking_Simulator_TestGame` 은 읽기만 하고, 작업 트리 상태(`6f210d2` + 미커밋 `scenes/main` 등)를 scratchpad 사본으로 복사해 썼습니다. 디버그 빌드 두 개 — 기준 main `9ac2e3e`(분리 worktree), 이 브랜치(main 병합 후 `f7f26d6`) — 의 `yunreal_player` 로 1280×720, 30프레임 헤드리스 캡처를 했습니다. 시점은 `apply_bundle2/tools/mk.py` 의 gm 8개·sea 3개와 `verify_requests_23ed0de/tools/mk.py` 의 봉수대 점화(`beacon_flame_1` 점화 높이, 스크립트 끔)이고, 태양은 15:30 에 고정했습니다.

| 시점 | `lit.png` | 검증 오류(기준/브랜치) |
|---|---|---|
| gm_start, gm_tangerine, gm_altar, gm_altar_far, gm_orchard, gm_oreum, gm_pearl, gm_lighthouse | **8개 모두 바이트 동일** | 0 / 0 |
| sea_coast, sea_shallow, sea_sea | **3개 모두 바이트 동일** | 0 / 0 |
| beacon_lit | 첫 쌍은 1픽셀(1단계) 차이. 같은 빌드를 다시 돌려도 **두 빌드 모두 같은 두 해시**(`09192bd58358`, `492ad414cfb4`) 사이를 오갑니다. 기준 main 만으로도 재현되는 레거시 `ParticleEmitter` 의 실행 간 차이이며, 같은 해시끼리는 바이트 동일합니다 | 0 / 0 |

- 패스 목록도 두 빌드가 같습니다(게임 씬에는 `VfxEffect` 가 없습니다).

### 8.3 비용 (ms)

1280×720, 60프레임, 디버그 빌드, 5회 중앙값. 7.4 와 같은 씬(맑은 유리 + 짙은 유리 + 바다 + 공 이펙트 1개)입니다. 이제 이펙트가 있으면 유리 2장이 모두 늦게 그려집니다.

| 씬 | `pbr_deferred_lighting` | `vfx_effects_draw`(늦은 유리 포함) | 프레임 GPU | 프레임 CPU |
|---|---|---|---|---|
| 이펙트 없음 | 0.169 | — | 1.107 | 3.70 |
| 이펙트 있음(유리 2장 모두 late) | 0.178 | 0.013 | 1.194 | 5.15 |

2단계 전체 비용 요약:

| 항목 | GPU | CPU |
|---|---|---|
| 리뷰 렌더러 P2 품질 바닥(vortex_p2, 단계 high/low) | 약 0.03 / 0.015 ms | +3.0 / +0.8 ms(CPU 정렬·리드백) |
| 메인 런타임 이펙트 1개 + 늦은 유리 | +0.09 ms 프레임(그리기 0.013 ms) | +1.5 ms(디버그) |
| 이펙트 없는 씬 | 0(패스·자원 없음) | 0 |

### 8.4 남은 한계 (7.5 갱신)

1. **이펙트를 켜고 끄면 유리 모양이 달라집니다.** 이펙트가 하나라도 켜지면 모든 비수면 투명 메시가 late 경로로 옮겨집니다. 그때는 하늘 앞 유리가 지워지지 않고(기존 결함 7.5-2 를 피함) 포그가 빠집니다. 꺼지면 main 과 같은 모습(하늘 앞 유리 소실, 포그 적용)으로 돌아갑니다. main 의 기본 동작은 바꾸지 않았습니다.
2. **late 유리에는 포그·대기 원근이 없습니다.** 이펙트가 켜진 동안 씬의 모든 유리에 해당합니다(이전에는 이펙트보다 가까운 유리만). 투명 셰이더에 포그를 넣는 공유 셰이더 변경이 필요해 이번에는 하지 않았습니다.
3. **가까운 유리가 레거시 파티클을 덮습니다(Minor-2).** 레거시 `ParticleEmitter` 는 late 유리보다 먼저(같은 `taa` 앞 지점) 그려지므로, 파티클이 유리 앞에 있어도 이펙트가 켜진 동안은 유리가 그 위에 그려집니다. 고치려면 레거시 파티클도 같은 교차 목록에 넣어야 합니다.
4. 7.5 의 3·4·5·6·7 항(객체 단위 정렬, 인스턴싱 정렬, 물 굴절 속 이펙트, CPU 정렬 등)은 그대로입니다. 7.5-1 은 위 2 로 바뀌었습니다.
5. 리뷰 P2 시트의 이펙트 간 순서 키가 시선 깊이에서 거리 제곱으로 바뀌었습니다(8.1). 대표 시트는 다시 만들지 않았습니다.

### 8.5 커밋과 검증 기록

- 커밋: `3ef1d51`(정렬 키 통일), `fca2d24`(late 경로 일원화·IBL·NaN·주석), `f7f26d6`(main `9ac2e3e` 병합), 이 보고서 커밋. main 병합·push 는 하지 않았습니다.
- main 병합 후 `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`: **498개 중 498개 통과**, 컴파일 경고 0.
- `yr_runtime_tests "[vfx]"`: 7건 통과(새 '거리와 무관한 late 경로' 포함).
- 바뀐 공유 파일: `pbr_passes.hpp`(`set_late_transparents`, `PbrTransparentRange` 위치), `pbr_transparent.cpp`, `pbr_rdg.cpp`, `pbr_internal.hpp`, `runtime_frame.cpp`. 셰이더 변경은 없습니다.

### 8.6 2단계 대표 이미지 모음

| 내용 | 파일 |
|---|---|
| 리뷰 시트 P1 / P2(high) / 겹침 시트 | [sheet_vortex_p1](img/sheet_vortex_p1.png), [sheet_vortex_p2_high](img/sheet_vortex_p2_high.png), [overlap_sheet_p2_high](img/overlap_sheet_p2_high.png) |
| 1~6단계 전후 | [01_depth_scene](img/01_depth_scene.png), [01_02_overlap_sort](img/01_02_overlap_sort.png), [03_lod_levels](img/03_lod_levels.png), [03_04_far_lod_gate](img/03_04_far_lod_gate.png), [05_tiers](img/05_tiers.png), [06_soft_lit](img/06_soft_lit.png) |
| 메인 런타임 연동 전후 | [07_runtime_vfx](img/07_runtime_vfx.png), [08_runtime_vfx_crop](img/08_runtime_vfx_crop.png) |
| 투명 순서 합성 전후 | [09_transparent_order](img/09_transparent_order.png) |
