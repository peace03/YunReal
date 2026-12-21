# Phase E4(항목 214) 결과 — Effekseer 런타임 스파이크·`.efkefc` 변환기·절차적 재질 그래프

- 기준: `origin/main` `aa64146`(E1 병합본). 계획: [`PLAN.md`](PLAN.md). 미달 기록: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 도구: [`tools/e4_measure.py`](tools/e4_measure.py)(MCP `vfx.convert_efkefc`·`vfx.effekseer_status`·`render.profile_frame`·`material.graph_bake`), [`tools/bit_identity.py`](tools/bit_identity.py), [`tools/make_effects.py`](tools/make_effects.py)(효과 XML → 에디터 CLI), [`tools/make_scenes.py`](tools/make_scenes.py), [`tools/make_graphs.py`](tools/make_graphs.py), `scripts/perf_gate.py`, `scripts/check_third_party_licenses.py`.
- 원자료: [`results/`](results/)(`e4_summary.json`, `bit_identity.json`, `perf_gate_{new,base}.txt`). 캡처: [`shots/`](shots/). 효과·장면·그래프: [`effects/`](effects/), [`scenes/`](scenes/), [`graphs/`](graphs/).
- 측정 환경: RTX 3070 Laptop급 GPU, 릴리스(RelWithDebInfo, `-DYR_ENABLE_EFFEKSEER=ON`) 빌드, 1920×1080. 최종 측정은 다른 워커의 엔진 프로세스·컴파일러가 없을 때만 시작하고 10초마다 감시해, 끼어든 실행은 버리고 다시 쟀다(첫 최종 실행은 kelpfish 빌드와 겹쳐 폐기).

## 1. 결론

| 지표(PLAN 3절) | 목표 | 결과 | 판정 |
| :--- | :--- | :--- | :--- |
| Effekseer 효과 1개(스프라이트 약 2k) GPU | ≤ 0.3 ms | `effekseer_draw` **0.057 ms**(단일 프레임 9회 중앙값, 범위 0.057~0.058) | 통과 |
| 효과 10개 GPU(인스턴스 8,588) | ≤ 1.0 ms | **0.239 ms**(0.238~0.242) | 통과 |
| 검증 오류 | 0 | 렌더 패스 의존성 수정 전 **10건**(VUID-vkCmdDrawIndexed-renderPass-02684) → **0건**(측정 5장면·캡처·결정론·재질·시험 모두) | 통과 |
| 첫 사용 파이프라인 | 0(프리웜 뒤) | LLGI 파이프라인 프리웜 직후 1 → 670프레임 그린 뒤 1(**새로 만든 것 0**), 5장면 모두 | 통과 |
| CPU 업데이트 + 기록 | 기록(목표 ≤ 0.5 ms / 10개) | 10개 0스레드 **6.46 ms** → 워커 4스레드 **5.12 ms**. 1개 2.05 → 1.12 ms | **미달(IMPOSSIBLE 1)** |
| 메모리 | 기록 | Effekseer CPU 힙 **65.3 MB**(풀 예약: 인스턴스 16,000·사각형 20,000, 효과 1개 65.31 / 10개 65.35 MB). VRAM budget 사용량 8,018 MB로 MB 해상도에서 차이 0. 효과 로드 2.9~5.1 ms | 기록 |
| 결정론 | 0픽셀 | 같은 시드 새 세션 2회, 150프레임: 트리오 **0픽셀**, 10개(워커 4스레드·청크 병렬) **0픽셀** | 통과 |
| 재질 타일 이음매 ΔE76 초과분 | ≤ 2 | 5종 **−0.73~0.28**, `.ptex` −0.04. 대조군(타일링 끔) **10.32** | 통과 |
| Conditioner·provenance | 5종 통과 | 5종 + 대조군 + `.ptex` = **7/7 통과**, PBR 수정 0 | 통과 |
| CPU ↔ Slang 오차(512²) | ≤ 1/255(3.9e-3) | 최대 **2.8e-4**(대조군), 5종 1.3e-6~7.5e-5. 1/255 넘는 값 0개 | 통과 |
| 베이크 시간 1024² | 기록 | CPU 16스레드 396~1,539 ms(녹 1스레드 15,748 ms), GPU 24.5~116.8 ms(+Slang 컴파일 1.0~1.2 s) | 기록 |

가드레일:

| 항목 | 기준 | 결과 |
| :--- | :--- | :--- |
| 경로 D D12 1080p p50 | ≤ 15.0 ms | player **13.43** / review_cam **13.36 ms**(perf_gate 3회). 같은 시각 기준 `aa64146` 13.51 / 13.36 ms |
| perf_gate | 통과 | **PASS**(player p99 14.07, review_cam 14.37 ms, 정상 상태 새 파이프라인 0, 검증 오류 0). 기준 14.42 / 14.18 ms |
| 검증 오류 | 0 | 측정·캡처·비트 동일·perf_gate 모두 **0** |
| 옵션 OFF·효과 없음 = 비트 동일 | 0픽셀 | 기준 `aa64146` 대 새(ON)·OFF 빌드, 7장면 10시점 + 새 재실행: **모두 0픽셀**(경로 D player 시점은 기준의 첫 냉시작 캡처만 28픽셀·최대 1 차이 → 기준 재실행 2회는 새·OFF와 0픽셀, 6절) |
| 기존 시험 | 통과(지형 G-Buffer 2.0 ms 제외) | E2·E3 병합본으로 리베이스한 뒤 디버그 전체 **966/966**. 리베이스 전 948/948(첫 실행의 52건 실패는 이 작업 트리에 `sdk/ts/node_modules`가 없어서였고, `npm ci` 뒤 52건 재실행 모두 통과). 릴리스(Effekseer 켬) asset 100·anim_vfx 106·ai_bridge 55사례 통과 |
| 경고 | 0 | 프로젝트 코드 경고 0(`/W4 /WX`). Effekseer 대상만 `/W0` |
| 고지 | 누락 0 | `check_third_party_licenses.py` OK(27 CPM + 2) |

판정: **Effekseer 런타임 연동은 PLAN 4절 킬 조건에 걸리지 않아 유지**(빌드 옵션, 기본 꺼짐). 단 CPU 비용(인스턴스당 약 0.6 µs, 대부분 단일 스레드 정점 생성)이 커서 많은 입자에는 맞지 않는다. 그래서 **변환기를 함께 채택**한다: 스프라이트 위주 효과는 `.efkefc` → 엔진 GPU VFX로 옮기고(분수 2,000개 = CPU 0 ms), Effekseer는 인스턴스가 적은 리본·궤적 강조 효과에 쓴다. 재질 그래프는 모든 기준 통과.

## 2. 구현 요약

모든 새 기능은 기본 꺼짐이다. 옵션을 끈 빌드에는 Effekseer 코드가 들어가지 않고, 켠 빌드도 장면에 `.efkefc`/`.efk` `VfxEffect`가 없으면 패스를 등록하지 않는다.

| 영역 | 추가 | 켜는 방법 |
| :--- | :--- | :--- |
| 빌드 | `YR_ENABLE_EFFEKSEER`(기본 OFF): CPM `URL_HASH`로 고정한 `EffekseerForCpp1.80.8.zip`의 Effekseer·RendererCommon·LLGI·Vulkan만 빌드(glslang·DX·GL·사운드·예제 없음, `/W0`) | CMake 옵션 |
| RHI | `IRhiDevice::native_vulkan()`, `IRhiCommandList::execute_native(name, textures, callback)`(NVRHI 상태 전이 → 네이티브 `VkCommandBuffer` 콜백 → 상태 캐시 무효화, 타임스탬프 포함) | API(추가만) |
| 렌더 | `render::EffekseerEffects`: 엔진 `VkDevice`·큐 공유, 자체 `VkRenderPass`(LLGI와 같은 서브패스 의존성 4개), 역 Z(`isReversedDepth_`), 프레임버퍼 캐시, `taa` 앞 `effekseer_draw` 패스, `prewarm()`(16×16 오프스크린에 모든 효과를 12프레임 그려 파이프라인 생성), 할당 훅 힙 계측, 워커 스레드(기본 4, `YR_EFFEKSEER_THREADS`로 바꿈) | 옵션 + `VfxEffect.recipe`에 `.efkefc` |
| 런타임 | `VfxEffect.recipe`가 `.efkefc`/`.efk`면 엔진 VFX 대신 Effekseer로 보냄(스키마 변경 없음), 장면 로드 때 미리 읽기 + 프리웜, 엔티티 id 기반 고정 시드, `particles_frozen`이면 dt 0 | 자동 |
| 변환기 | `asset::read_efkefc`·`convert_efkefc_to_vfx_recipe`: 청크·zlib·키 사전 트리 디코드 → 스프라이트/리본/궤적 노드를 VfxRecipe 레이어로(수명·생성 수·PVA 속도·중력·크기·색 sRGB→선형·가산 혼합·발광). 옮기지 못한 필드는 레이어별 `dropped` | MCP `vfx.convert_efkefc` |
| 재질 그래프 | `asset::MaterialGraph`(`*.yrmatgraph.json`, `.ptex` 부분 가져오기): 노드 13종, CPU 인터프리터(행 띠 병렬), 그래프 → Slang 생성(노드당 텍셀마다 1회 평가, 노이즈 호출 1곳 `[noinline]`), PNG·미리보기 GLB·Conditioner·provenance | MCP `material.graph_bake` |
| GPU 베이크 | `render::bake_material_graph_gpu`: 생성 Slang 컴파일 → 컴퓨트 디스패치 → 읽기 | `material.graph_bake`의 `gpu:true` |
| MCP | `material.graph_bake`, `vfx.convert_efkefc`, `vfx.effekseer_status`(문서 05 표) | — |

## 3. Effekseer 런타임 스파이크 측정

검증 레이어 켬, 300프레임 p50·p95, 패스 시간은 단일 프레임 9회 중앙값([`results/e4_summary.json`](results/e4_summary.json) `effekseer`).

| 장면 | 인스턴스 | p50 / p95 ms | GPU 합계 ms | `effekseer_draw` ms | 그리기 호출 / 정점 |
| :--- | ---: | :--- | ---: | ---: | :--- |
| `e4_none`(전) | 0 | 2.71 / 3.57 | 2.12 | — | — |
| `e4_one`(분수 1) | 1,995 | 3.32 / 5.34 | 2.03 | 0.057 | 1 / 7,976 |
| `e4_trio`(분수·리본·궤적) | 2,179 | 3.37 / 4.62 | 2.04 | 0.072 | 3 / 10,696 |
| `e4_ten`(분수 4·리본 3·궤적 3) | 8,588 | 8.95 / 11.59 | 2.30 | 0.239 | 3 / 40,288 |
| `e4_trio_converted`(변환 → 엔진 VFX) | 0 | 2.77 / 4.16 | 2.15 | — | — |

CPU(검증 끔, 3회 중앙값, `cpu_threads`):

| 장면 | 워커 | p50 ms | 업데이트 ms | 기록 ms | 그중 `DrawSets` ms |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `e4_none` | 0 / 4 | 2.67 / 2.68 | — | — | — |
| `e4_one` | 0 / 4 | 2.72 / 2.71 | 0.81 / 0.38 | 1.23 / 0.75 | 1.16 / 0.71 |
| `e4_ten` | 0 / 4 | 7.65 / 6.89 | 2.84 / 1.66 | 3.62 / 3.47 | 3.50 / 3.36 |

- GPU는 여유가 크다(10개 0.24 ms). 프레임 시간 증가는 거의 모두 CPU다. 워커 4스레드는 업데이트만 줄이고(청크 병렬), 정점 생성(`DrawSets`)은 `Manager::Draw`를 부른 스레드에서 돈다(IMPOSSIBLE 1).
- 처음 측정에서 업데이트·기록이 2~3배 크게 나온 실행은 다른 워커의 컴파일과 겹친 것이었다. 같은 실행 파일을 조용할 때 다시 잰 값이 위 표다.
- 검증 오류 10건의 원인: 자체 `VkRenderPass`에 서브패스 의존성이 없어 LLGI 파이프라인을 만든 렌더 패스와 "호환되지 않음"(`dependencyCount`)이었다. LLGI와 같은 의존성 4개(색·깊이 × 앞·뒤, `BY_REGION`)를 넣어 0이 됐다.
- 역 Z: Vulkan `Create()`가 깊이 비교를 `LessEqual`로 고정하므로 LLGI 렌더러의 보호 멤버 `isReversedDepth_`를 파생 구조체의 멤버 포인터로 켠다(Effekseer 소스 수정 없음). 캡처에서 분수 입자가 벽·바닥에 정상적으로 가려진다.

## 4. `.efkefc` 변환기

같은 세 효과를 `vfx.convert_efkefc`로 옮겨([`effects/converted/`](effects/converted/)) 엔진 VFX로 그렸다(`results/e4_summary.json` `convert`·`converter_fidelity_pixels`).

| 효과 | 노드 → 레이어 | 개수(예상 생존) | 수명 | 바뀐 픽셀 Effekseer → 변환 | `dropped` |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 분수 | 스프라이트 1 → `sprite` 1 | 2,000(2,000) | 1.67 s(지터 0.18) | 21,311 → 33,915 | 텍스처(절차 소프트 마스크로) |
| 나선 리본 | 리본 2 → `ribbon` 2 | 2(40점) | 0.67 s | 5,289 → 4,228 | 부모 회전, 텍스처, 1 → 2 올림 |
| 혜성 궤적 | 궤적 3 → `ribbon` 3 | 2(30점) | 0.5 s | 10,390 → **84** | 부모 회전, 앞·뒤 폭, 가장자리 색 |

- 분수는 개수·수명·속도(3.6~7.2 m/s)·중력(−9.72 m/s²)·색이 그대로 옮겨진다. 픽셀이 더 많은 것은 엔진 입자가 깊이 시험 없이 그려져 바닥 아래로 떨어진 입자도 보이기 때문이다.
- 리본·궤적은 부모 노드 운동이 모양을 만드는 효과라 옮길 수 없다(IMPOSSIBLE 2).
- 엔진 런타임 VFX에서 `count`가 1인 리본 레이어는 아무것도 그리지 않았다(2이상은 그림, 원인 미확인 → 남은 문제 2). 변환기는 1을 2로 올리고 `dropped`에 적는다.
- 변환 결과는 엔진 VFX 스키마를 그대로 통과하고(`render::load_vfx_recipe`, anim_vfx 시험), 깨진 입력은 거부한다(asset 시험).

## 5. 절차적 재질 그래프

그래프 5종 + 대조군 + `.ptex` 1종([`graphs/`](graphs/)), 1024²(`results/e4_summary.json` `materials`).

| 그래프 | 노드 | 이음매 ΔE 초과분(albedo / height) | CPU 16스레드 ms | GPU ms(합계) | 512² 최대 오차 |
| :--- | ---: | :--- | ---: | :--- | ---: |
| 긁힌 도장 | 14 | −0.15 / −0.18 | 1,417 | 74.2(117) | 1.9e-6 |
| 얼룩 콘크리트 | 14 | 0.05 / 0.02 | 526 | 53.8(98) | 5.9e-6 |
| 먼지 플라스틱 | 12 | −0.60 / −0.04 | 396 | 24.5(66) | 1.3e-6 |
| 모서리 마모 | 15 | 0.28 / 0.03 | 489 | 49.2(90) | 4.0e-5 |
| 녹 | 15 | −0.73 / −0.04 | 1,539(1스레드 15,748) | 116.8(159) | 7.5e-5 |
| 녹, 타일링 끔(대조군) | 15 | **10.32** / 1.08 | 1,149 | 60.8(104) | 2.8e-4 |
| 녹 `.ptex`(Material Maker 형식) | 10 | −0.04 / 0.00 | 377 | 32.5(74) | 1.4e-5 |

- GPU는 CPU 16스레드보다 10~19배 빠르다. 생성 Slang 컴파일은 1.0~1.2 s(SPIR-V 약 155 KB). 처음 구현(노드마다 함수 인라인)은 SPIR-V 5.3 MB·컴파일 186~330 s였고, 노드를 텍셀당 한 번 평가하는 지역형 함수 + `[noinline]` 타일 노이즈 루프 하나로 바꿔 줄였다.
- 타일링: 노이즈를 주기 경계에서 4장 코사인 가중 혼합(평균 보존)으로 감싼다. 대조군이 10.3인 것은 같은 노이즈를 감싸지 않으면 이음매가 분명히 보인다는 뜻이다([`shots/e4_rust_tiling_2x2.jpg`](shots/e4_rust_tiling_2x2.jpg)).
- `.ptex`는 구조(`nodes`·`connections`·`parameters`)와 지원 노드 이름만 읽는다. `normal_map2`의 세기 등 대응 못 한 매개변수는 `warnings`로 보고한다. Material Maker 코드·예제·재질은 쓰지 않았다.

## 6. 비트 동일·perf_gate·시험

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), 1080p `lit`, 48프레임, 장면마다 새 세션): 경로 D D12(player·review_cam), 우프실론 core(2시점), Skyline 42 D1-a(2시점), 싼 가짜 렌더링 불꽃 입자·연기 8(엔진 VFX, 이번에 바꾼 VFX 수집 경로를 지나감), E4 빈 장면, 변환 트리오(엔진 VFX) = 10시점. 기준 `aa64146` 대 새 릴리스(Effekseer 켬), 새 대 새 재실행, 기준 대 OFF 빌드(`-DYR_ENABLE_EFFEKSEER=OFF`, 별도 빌드 폴더) **30쌍 중 29쌍 0픽셀**.
- 남은 1쌍(경로 D player, 기준 대 새·OFF 모두 28픽셀·최대 1/255)은 기준 실행 파일의 첫 캡처가 원인이다. 그 캡처만 장면 로드가 39 s(냉시작, 이후 25 s)였고, 같은 기준 실행 파일로 두 번 더 찍은 캡처는 첫 캡처와 똑같이 28픽셀 다르고 새·OFF 빌드와는 **0픽셀**이다. 즉 코드 차이가 아니라 기준 쪽 첫 실행의 흔들림이다(추가 10쌍 기록).
- 경로 D 에셋은 git 제외 폴더라 같은 커밋 스크립트로 만들어 둔 병렬 작업 트리(kelpfish)의 산출물을 읽기 전용으로 복사해 썼고, 측정 뒤 지웠다. 기준·새 실행이 같은 에셋을 쓰므로 비교는 유효하다.
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회, 검증 레이어 켬): 새(Effekseer 켠 빌드, 장면에 Effekseer 효과 없음) player p50 13.43 / p99 14.07, review_cam 13.36 / 14.37 ms, **PASS**. 같은 시각 기준 13.51 / 14.42, 13.36 / 14.18 ms. 렌더가 비트 동일하므로 차이는 실행 간 흔들림이다. [`results/perf_gate_new.txt`](results/perf_gate_new.txt), [`results/perf_gate_base.txt`](results/perf_gate_base.txt)
- 시험: 새 asset `[e4]` 5사례(그래프 파싱·위상 정렬·오류, 스레드 1 대 4 결정론·이음매, Slang 노드당 1회 평가·노이즈 호출 1곳, `.ptex` 가져오기, `.efkefc` 디코드·변환·깨진 입력 거부), anim_vfx `[e4]` 3사례(GPU 대 CPU 베이크 64² ≤ 1/255·검증 0, 변환 결과 VFX 스키마 통과, Effekseer 경로 분기·초기화·프리웜 ≥ 1 파이프라인·검증 0). 릴리스(켬)·디버그(끔) 모두 통과.
- 디버그 전체(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 첫 실행 948건 중 896건 통과, 실패 52건은 모두 TypeScript 도구(`sdk/ts/node_modules`의 esbuild·tsc)가 이 작업 트리에 설치되지 않아 생긴 스크립트·런타임 시험이었다. `npm ci` 뒤 실패 52건을 다시 돌려 모두 통과해 **948/948**. 지형 G-Buffer 시험도 이번에는 통과했다. `origin/main`(E2·E3 병합, `fe9898a`)으로 리베이스한 뒤 다시 돌린 디버그 전체는 **966/966** 통과, 릴리스(켬) asset 100·anim_vfx 112·ai_bridge 55사례 통과, 트리오 캡처는 리베이스 전과 0픽셀·검증 0.
- 빌드 스크립트의 헤더 의존성 검사가 OFF 빌드의 `effekseer_backend.cpp`(전부 `#if` 안이라 기록된 의존성 0)를 "유실"로 판정해 빌드 폴더를 지웠다. 내부 헤더 include를 `#if` 밖으로 옮겨 해결했다.

## 7. 라이선스

- Effekseer 1.80.8(MIT): `THIRD_PARTY_LICENSES.md`에 `LICENSE.txt`·`LICENSE_RUNTIME_VULKAN.txt` 전문과 LLGI 고지를 넣었다. **정정**: PLAN 1절은 LLGI를 MIT로 적었지만 패키지의 `src/3rdParty/LLGI/LICENSE`는 **zlib License**(Copyright (c) 2019 Altseed)다. 허용 라이선스라 판정은 바뀌지 않는다. 빌드에 들어가는 그 밖의 서드파티는 stb_image 개조본(`stb_image_effekseer.h`, MIT/퍼블릭 도메인)뿐이고 glslang은 컴파일하지 않는다.
- Effekseer 에디터는 작업 트리 밖에서 자체 XML → `.efkefc` 내보내기에만 썼다. 효과 3종·텍스처 2장은 [`tools/make_effects.py`](tools/make_effects.py)가 만든 자체 제작물이다. 샘플 이펙트·Material Maker 예제·Wicked 에셋은 쓰지 않았다.

## 8. Wicked Engine 참고 노트(구현 없음)

`turanszkij/WickedEngine`(MIT) `master`의 `wiEmittedParticle.h`·`wiTrailRenderer.h` 공개 헤더만 읽었다.

- 입자: 완전 GPU 구동. 입자 버퍼 + alive 목록 2개(핑퐁) + dead 목록 + 카운터 + 간접 인자 버퍼(kickoff·simulate·draw)로 방출·시뮬·그리기를 모두 간접 디스패치한다. CPU는 방출 수만 계산(`UpdateCPU`)한다. 이번 측정의 Effekseer CPU 병목(IMPOSSIBLE 1)이 없는 구조이고, 엔진 VFX가 이미 같은 쪽(GPU 시뮬)이다.
- 기능 플래그: 거리 정렬(`FLAG_SORTING`, 거리 버퍼), 깊이 버퍼 충돌(`FLAG_DEPTHCOLLISION`, 반발 계수), SPH 유체(격자 셀·밀도 버퍼), 스프라이트 시트 프레임 블렌딩, 메시 표면 방출(정점 위치·법선·UV 버퍼 뷰), 레이트레이싱용 프리미티브 버퍼, 컬링된 간접 버퍼. 셰이더 종류는 soft·soft distortion·simple·soft lighting.
- 엔진에 시사하는 점: (1) 깊이 버퍼 충돌은 엔진 VFX의 평면 바닥(P4)보다 일반적이다 — 변환된 분수처럼 바닥 아래로 떨어지는 입자 문제를 푼다. (2) 리본은 입자 시스템과 별개인 `TrailRenderer`(점 목록 + 폭·색, `Cut`·`Fade`, 깊이 소프트닝)로, 게임 코드가 점을 넣는 방식이다. Effekseer 궤적처럼 부모 운동이 모양을 만드는 효과를 엔진에 옮길 때 참고할 만한 단순한 모델이다(IMPOSSIBLE 2).
- 절차적 재질 그래프는 없다(재질은 텍스처 슬롯 + 매개변수). 이번 재질 그래프와 겹치는 부분은 없다.

## 9. 캡처(사본 `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\`)

| 파일(절대 경로) | 내용 |
| :--- | :--- |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_before_none.png` | 전: 효과 없는 장면 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_after_effekseer_trio.png` | 후: Effekseer 분수·나선 리본·혜성 궤적(역 Z 깊이 가림) |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_after_converted_trio.png` | 후: 같은 효과를 변환해 엔진 VFX로(리본은 곧은 띠, 궤적은 사라짐) |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_after_effekseer_ten.png` | 후: Effekseer 10개 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_material_sheet.png` | 재질 7종 albedo·normal·ORM |
| `C:\Users\yph20\AppData\Local\YunReal\phase_e4_shots\e4_rust_tiling_2x2.png` | 녹 2×2 타일: 타일링 켬 대 끔 |

같은 파일이 [`shots/`](shots/)에 JPEG로 커밋되어 있다.

## 10. 재현

```powershell
cmake --preset windows-msvc-release -DYR_ENABLE_EFFEKSEER=ON
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
# (선택) 효과 다시 만들기: Effekseer 1.80.8 에디터 필요
python -P docs/experiments/phase_e4/tools/make_effects.py --editor <Effekseer.exe>
python -P docs/experiments/phase_e4/tools/make_scenes.py
python -P docs/experiments/phase_e4/tools/make_graphs.py
python -P docs/experiments/phase_e4/tools/e4_measure.py
# 비트 동일(기준 aa64146 릴리스, 옵션 OFF 빌드, 경로 D 에셋 준비 뒤)
python -P docs/experiments/phase_e4/tools/bit_identity.py --base <aa64146 yunreal_player.exe> --off <OFF yunreal_player.exe>
python scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam
python scripts/check_third_party_licenses.py
```

## 11. 남은 문제

1. Effekseer CPU 비용(IMPOSSIBLE 1). 채택하려면 `Manager::Draw`를 보조 커맨드 버퍼로 다른 패스와 병렬 기록하거나 Effekseer GPU 파티클 노드를 평가해야 한다. 지금은 인스턴스 수 예산(효과당 수백~2k)을 운영 규칙으로 둔다.
2. 엔진 런타임 VFX에서 `count: 1` 리본 레이어가 그려지지 않는다(`count: 2` 이상은 정상). 이 묶음 범위(엔진 입자 시스템)를 벗어나 원인은 찾지 않았고 변환기에서만 피했다.
3. 엔진 VFX 입자는 깊이 시험을 하지 않는다. 바닥 아래로 떨어지는 효과는 P4 바닥 평면을 쓰거나 깊이 충돌(Wicked 노트)을 도입해야 한다.
4. 변환기는 부모 운동·텍스처·곡선 색·회전을 옮기지 못한다(IMPOSSIBLE 2). 리본·궤적 이식은 VfxRecipe에 이미터 경로 운동이 생긴 뒤에 다시 본다.
5. 재질 GPU 베이크는 첫 호출마다 Slang 컴파일 1 s가 든다. 그래프 해시로 SPIR-V를 캐시하면 없앨 수 있다(이번에는 `use_cache=false`).
