# Phase E5(항목 215) 결과 — AI 스킬 패밀리·품질 게이트/개선 루프·오디오 생성

- 기준: `origin/main` `9ada870`(E1~E4 병합본). 계획: [`PLAN.md`](PLAN.md). 불가·미달: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 장비: AMD Ryzen 7 5800H(8코어 16스레드) 노트북. 오디오·비트 동일 측정은 같은 GPU를 쓰는 디버그 전체 시험(ctest)과 겹쳐 돌았다. 품질 게이트·개선 루프 최종 수치와 perf_gate는 ctest가 끝난 뒤 다른 엔진·컴파일러 프로세스가 없을 때 쟀다. GPU 판정은 단일 프레임 GPU 타임스탬프 중앙값으로 하고, 프레임 p50은 15 ms 가드레일 확인에만 쓴다(D1-b·E3 LOG와 같은 방식).
- 모든 측정은 릴리스 `-DYR_ENABLE_AUDIO_GEN=ON` 빌드의 `yunreal_player --mcp`에서 엔진 MCP 도구로만 했다.

## 1. 결론

| 지표 | 목표 | 결과 |
| :--- | :--- | :--- |
| 라우팅 평가 30문항 | ≥ 90% | 키워드 라우터 **93.3%**(28/30, 표를 문항에 맞춰 고치지 않은 첫 실행), LLM 라우터(`claude -p`, 스킬 설명만 제공) haiku **100%**·sonnet **100%** |
| 스킬 린트 | 오류 0 | 스킬 10개, 본문이 부르는 MCP 도구 77개 모두 엔진 등록 81개 안에 있음, 경로·라우터 표·미러 **오류 0** |
| quality-gate | 장면 1개 ≤ 5분, 단일 점수 JSON | `upsilon_core` 1회 판정 **2.7~3.0 s**(새 세션 재검증 기준), 0~100 점수 + 항목별 실패 JSON. 깨끗한 장면 3회 모두 **100점 통과** |
| refine-loop | 결함 3종 중 ≥ 2종을 ≤ 3회 안에 통과, 다른 지표 악화 0 | **3종 모두** + 3종 동시 결함까지 **12/12 실행 통과**(반복 1~3회, 실행당 11.8~19.6 s, 경합 상태의 앞선 3회 12/12도 통과). 최종 판정은 새 플레이어 세션에서 다시 함. 되돌린 단계 3회, 채택한 단계 중 다른 지표 악화 0 |
| TTS | CPU RTF ≤ 0.3 | ORT 기본(물리 코어 8) **0.259**(p50), 4스레드 0.342, 1스레드 0.720 → 기본 설정은 통과, 4스레드 고정은 미달(IMPOSSIBLE 3) |
| `verify_wav` | 결함 100% 검출, 정상 20개 오탐 0, 재생성 ≤ 3회 | 결함 60개 **60/60 검출**(무음·클리핑·과레벨 각 20/20), 정상 20개 **오탐 0**, 재생성 **60/60 통과·최대 2회 시도** |
| 한국어 TTS | — | 불가(Kokoro-82M에 한국어 음성 0개, IMPOSSIBLE 1) |
| ML SFX | 상업 이용 확인 또는 로컬 전용 | 상업 이용 가능한 후보 0개 → 받지 않음(IMPOSSIBLE 2). 절차적 레시피 15종으로 대체. **항목 217 후속**: 오너 약관 동의 뒤 Stable Audio Open 1.0을 로컬에서만 실증(9절) → 게이트 1회 통과 **77%**(23/30), 생성 **0.22초/초**(절차 레시피의 약 1/126), 매출 조건부 약관 → 엔진 백엔드로 넣지 않음(IMPOSSIBLE 2-1) |
| 옵션 끔/미사용 = 비트 동일 | 0픽셀 | 7장면 14시점 중 13시점 0픽셀. 남은 경로 D player는 실행 간 흔들림(기준끼리도 갈림, 6절) |
| 경로 D D12 p50 · perf_gate · 검증 오류 · 기존 시험 · 라이선스 | 가드레일 | 6절 |

## 2. 구현 요약

| 묶음 | 파일 |
| :--- | :--- |
| 스킬 10종 | `.claude/skills/yunreal-*/SKILL.md`(원본) → `.agents/skills/`(미러, `scripts/skills_sync.py`). 라우터 `yunreal-expert` + 도메인 9종(quality-loop, perf, audio, vfx-material, character-anim, asset-mesh, world, render-look, scene). 문구는 모두 자체 작성했고, scenario-labs/skills는 폴더 구조(frontmatter `name`·`description` + 본문)만 참고했다. Apache-2.0 `skill-creator`는 열지 않았다 |
| 스킬 검증 | `scripts/skills_lint.py`: frontmatter·이름·필수 절, 본문 백틱 MCP 도구명이 엔진 소스의 등록 목록에 있는지, 백틱 경로 존재, 라우터 표와 스킬 폴더 일치, 미러 최신 여부. `scripts/skill_route_eval.py` + [`routing_eval.json`](routing_eval.json) |
| 품질 게이트 | `scripts/quality_gate.py` + 장면 설정 `scripts/quality_gates/upsilon_core.json`. 항목: 예산(가중 30), 시야선(25), 콜라이더 누락(20), 노출(15), 검증 오류(10) |
| 개선 루프 | `scripts/refine_loop.py`. 결함 시드 [`defects/`](defects/)(엔티티 주소 패치) |
| audio_gen | `engine/audio_gen`(L2 `yr_audio_gen`, `YR_ENABLE_AUDIO_GEN` 기본 꺼짐), MCP `engine/ai_bridge/src/mcp_audio_gen_tools.cpp`(`audio.gen_status`·`audio.tts`·`audio.generate_sfx`·`audio.verify_wav`), 시험 `tests/unit/audio_gen`(8사례) |
| 빌드 | `cmake/Dependencies.cmake` `yr_add_onnxruntime()`(공식 zip을 CPM `URL_HASH`로 고정, 헤더만 사용), `cmake/RuntimeDlls.cmake` `yr_deploy_onnxruntime()`(DLL 2개 + `LICENSE` + `ThirdPartyNotices.txt`를 실행 파일 옆 `onnxruntime/`에 배치, 고지 파일이 없으면 설정 오류). 런타임은 `LoadLibraryExW`로 전체 경로를 지정해 로드한다(`System32\onnxruntime.dll` 충돌 방지, C API만 사용) |

## 3. 스킬·라우팅

- 라우팅 평가([`results/routing_eval.json`](results/routing_eval.json)): 문항 30개(한국어 20·영어 10, 도메인별 2~5개)는 라우팅 표와 설명을 다 쓴 뒤 사용자 요청처럼 작성했다. 표는 문항을 본 뒤 고치지 않았다.
  - 키워드 라우터 28/30(한 20분의 19, 영 10분의 9). 틀린 2문항은 둘 다 quality-loop가 정답인데 scene으로 갔다: "콜라이더 **빠진**"(표에는 "콜라이더 누락"), "fix whatever makes this **scene** fail its checks". 동의어와 "장면/scene" 같은 일반어 가중이 키워드 방식의 한계다.
  - LLM 라우터(스킬 `name: description`만 넣고 30문항을 한 번에 질의) haiku 30/30, sonnet 30/30. 실제 Claude Code는 이 방식(설명 기반 선택)으로 스킬을 고르므로 실사용 기준은 이 값이다.
  - 편향: 문항과 표·설명을 같은 작성자(워커)가 썼으므로 낙관적일 수 있다. 오답 2개가 동의어·일반어 문제라는 점이 이 편향의 크기를 보여 준다.
- 린트: `python -P scripts/skills_lint.py` → `10 skills, 77 tools referenced / 81 registered, 0 findings`.

## 4. 품질 게이트·개선 루프(실제 장면 `samples/upsilon/upsilon_core`)

- 설정: 예산 GPU 2.6 ms(깨끗한 장면 1.85~1.87 ms × 약 1.4. 경합 상태에서는 1.75~1.79 ms였다) / p50 15 ms, 시야선 4쌍(ViewValveRoom→ValveWheel, ViewTerminalRoom→Terminal, ViewDoorApproach·ViewEntry→BulkheadDoor, `look_at`, 가시율 ≥ 0.5), 콜라이더 규칙(최대 변 ≥ 0.3 m, 두께 ≥ 0.1 m, `decor`·`no_collider`·`vfx` 제외), 노출 캡처 2시점(검정 ≤ 30%, 흰 포화 ≤ 2%).
- 결함 시드: 콜라이더 누락 = `Terminal`의 RigidBody·Collider 제거. 시야선 = 밸브 시선 위에 0.9×1.8×0.9 m 정적 상자 `SupplyStack` 추가. 예산 = DDGI 광선 256 + ReSTIR 후보 32 켬. 동시 = 셋 다.
- 결과([`results/refine_summary.json`](results/refine_summary.json), 경합 없는 상태 3회. 깨끗한 장면 3회는 100점, GPU 1.85~1.87 ms, p50 3.02~3.07 ms):

  | 결함 | 처음 점수 | 반복 | 최종(새 세션) | 실행 s | GPU ms 처음 → 최종 |
  | :--- | :--- | :--- | :--- | :--- | :--- |
  | 콜라이더 누락 | 97.78 ×3 | 1, 2, 1 | 100 ×3 | 11.8~14.9 | 1.81~1.89 → 1.86~1.91 |
  | 시야선 | 93.75 ×3 | 2, 1, 1 | 100 ×3 | 11.9~15.0 | 1.83~1.88 → 1.85~1.88 |
  | 예산 초과 | 70.0 ×3 | 3, 2, 2 | 100 ×3 | 16.4~19.6 | 3.91~4.00 → 1.86~1.89 |
  | 동시 3종 | 63.16 / 62.82 / 61.59 | 2, 2, 2 | 100 ×3 | 16.4~17.3 | 3.83~3.92 → 1.84~1.87 |

  경합 상태(디버그 ctest와 동시)에서 먼저 돌린 3회도 12/12 통과했다(반복 1~3회, 13.6~23.8 s, 예산 결함은 DDGI 광선 256→128→64로 2.5 ms까지 낮춰 통과한 실행 포함).
  - 보정 내용: 콜라이더 = `Terminal`에 static RigidBody + box 반크기 [0.6, 0.6, 0.3](원본 값과 같음). 시야선 = `SupplyStack`을 시선 수직 방향으로 1.15 m 이동(전/후 캡처 [`shots/refine_blocked_sightline_before.jpg`](shots/refine_blocked_sightline_before.jpg) → [`_after.jpg`](shots/refine_blocked_sightline_after.jpg), 동시 결함 [`shots/refine_combined_before.jpg`](shots/refine_combined_before.jpg) → [`_after.jpg`](shots/refine_combined_after.jpg)). 예산 = 가장 비싼 묶음 ReSTIR(1.02~1.07 ms) 끄기 → DDGI(0.85~0.89 ms) 끄기. 광선 절반으로 덮을 수 없는 초과분이면 규칙이 바로 끄기를 고른다.
  - 되돌림 3회(경합 없는 3회 기준): (a) 예산 1회차 실행에서 DDGI 광선을 절반으로 줄인 단계가 GPU ms를 오히려 올렸다(총점 94.09 → 91.02). 루프가 되돌리고 같은 묶음을 "끄기"로 올려 통과했다. 경합 상태 실행에서도 같은 일이 한 번 있었다. 광선 수를 바꾸면 프로브가 다시 수렴하는 비용이 측정 창에 들어오는 것으로 본다. (b) 시야선·콜라이더 단계가 맞는 보정인데도 총점이 떨어진 경우 2회(97.65, 98.76). 원인은 라이브 `scene.patch` 직후 같은 세션에서 GPU ms가 0.2~0.7 ms 높게 나온 것이다(12회 중 5회, 예: 1.84 → 2.55 ms). 같은 보정을 다시 적용하거나 새 세션에서 재면 정상값(1.85~1.91)이 나오므로, 패치 직후의 일시적 비용(리소스 재업로드·가속 구조 재빌드로 추정, 원인 미확인)이다. 루프는 되돌린 뒤 같은 보정을 다시 적용해 통과했다. 최종 판정을 새 세션 재검증으로 하는 이유다.
- 게이트 한 번: 2.7~3.0 s(새 세션 재검증 24회, 측정 120 + 워밍업 120프레임, 단일 프레임 7회, 시야선 4쌍, 1080p 캡처 2장). 플레이어 시작·장면 로드를 합쳐도 실행당 20 s 미만이다.
- 다른 장면에 쓰려면 장면별 설정(예산·시야선 쌍·캡처 카메라)을 새로 써야 한다. 메시 콜라이더 판정은 기본 도형 cube와 설정의 `bounds` 힌트가 있는 메시만 본다(외부 glb는 힌트가 필요).

## 5. 오디오 생성(`yr_audio_gen`)

- 측정: [`tools/e5_audio_measure.py`](tools/e5_audio_measure.py) → [`results/audio_measure.json`](results/audio_measure.json). 시작 전에 모델 캐시와 결과 캐시를 지워 온디맨드 경로부터 쟀다.
- 온디맨드 모델: 첫 `audio.tts`(`download: true`)가 `model_quantized.onnx`(92.4 MB)·`config.json`·misaki 사전 2개·음성 1개를 고정 URL에서 받아 SHA-256을 확인하고 합성까지 **6.8 s**에 끝냈다. 캐시 크기 95 MB(`%LOCALAPPDATA%\YunReal\models\kokoro-82m-v1.0-onnx`). 세션 생성(모델 로드)은 스레드 설정마다 1.18~1.44 s다.
- TTS 속도(문장 10개 × 3회, 첫 회는 워밍업으로 제외, 결과 캐시 끔, 같은 플레이어 프로세스):

  | intra-op 스레드 | RTF p50 | RTF 최대 | 합계 RTF |
  | ---: | ---: | ---: | ---: |
  | 1 | 0.720 | 0.753 | 0.722 |
  | 4 | 0.342 | 0.352 | 0.344 |
  | 기본(0 = 물리 코어 8) | **0.259** | 0.277 | 0.263 |

  별도 탐색(2회 중 두 번째, 문장 10개): 2스레드 0.475, 6스레드 0.304, 8스레드 0.268. G2P는 문장당 0.04~0.05 ms다.
- G2P: misaki 미국 영어 사전(`us_gold`·`us_silver`) 조회 + 규칙(강세, `-s`·`-ed`·`-ing` 어간, 고유명사 철자, 숫자·서수·연도·소수 읽기)을 C++로 다시 썼다. 예: "Hello, world!" → `həlˈO, wˈɜɹld!`. 사전에 없는 단어는 거부(`unknown_words` 반환)하고, `spell_unknown: true`면 철자로 읽는다. espeak-ng는 쓰지 않는다.
- WAV 게이트 혼동 행렬(정상 = TTS 6·신스 SFX 8·절차 SFX 6, 결함 = 같은 20개 각각에 무음·클리핑·+12 dB 과레벨 주입):

  | | 게이트 통과 | 게이트 실패 |
  | :--- | ---: | ---: |
  | 정상 20 | **20** | 0 |
  | 결함 60 | 0 | **60** |

  결함은 첫 시도(원시 출력에 무음·클리핑, 완성 출력에 과레벨)에만 넣었으므로 같은 호출이 재생성도 잰다. 60개 모두 다음 시도(SFX는 시드 +7919, TTS는 속도 0.97)에서 통과했고 최대 시도 수는 2다. 저장한 16비트 WAV 20개를 `audio.verify_wav`로 다시 판정한 결과도 20/20 통과다. 완성 출력은 통합 라우드니스 -28.3 ~ -15.99 LUFS, 트루 피크 -11.4 ~ -2.91 dBTP다.
- 결과 캐시(입력 + 모델 해시 SHA-256 키, 16비트 WAV): TTS 907 → 19 ms. SFX는 합성 자체가 6~115 ms라 캐시 이득이 작다(폭발 49 → 21 ms, 레이저 6.3 → 7.7 ms).
- 청취용 WAV 사본(승인 전 삭제 금지): `C:\Users\yph20\AppData\Local\YunReal\phase_e5_shots\audio\`
  - TTS: `tts_00.wav`~`tts_05.wav`(af_heart·am_michael 번갈아)
  - 신스 SFX: `sfx_00.wav`(retro laser)·`sfx_01`(coin)·`sfx_02`(jump)·`sfx_03`(explosion)·`sfx_04`(hit)·`sfx_05`(click)·`sfx_06`(chime)·`sfx_07`(whoosh)
  - 절차 SFX: `proc_00.wav`(footsteps)·`proc_01`(wind)·`proc_02`(rain)·`proc_03`(impact)·`proc_04`(long low wind)·`proc_05`(light rain)
- 시험: `yr_audio_gen_tests` 8사례(WAV 게이트 정상·결함 판정, WAV 왕복, SFX 키워드 전수 통과·시드 결정성, 결함 주입 재생성, G2P, TTS 끝까지) 릴리스 단언 184개 통과, 디버그 전체 실행에서도 TTS 사례 포함 통과(6.4 s). TTS 사례는 모델 캐시가 없으면 SKIP한다(CI에서 받지 않도록).

## 6. 가드레일

- 비트 동일([`results/bit_identity.json`](results/bit_identity.json), [`results/bit_identity_reruns.json`](results/bit_identity_reruns.json), 1080p `lit` 48프레임, 캡처마다 새 세션): 기준 `9ada870` 릴리스 대 새 릴리스(오디오 생성 켬, ORT 배치·MCP 도구 등록, 장면은 쓰지 않음). 경로 D D12(player·review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c·D1-d 각 2시점 = 14시점.
  - 13시점은 기준 대 새, 새 대 새 재실행 모두 **0픽셀**.
  - 경로 D player는 기준 대 새 27픽셀(최대 1/255)이고 새 대 새 재실행도 3픽셀 차이다. 기준·새 실행 파일로 2번씩 더 찍었더니 캡처 7장이 몇 개의 출력 군집으로 나뉘었다. 기준 2장과 새 2장(`base`, `base_r2`, `new_r1`, `new_r2`)은 서로 **0픽셀**이고, 나머지는 같은 실행 파일끼리도 1~27픽셀 다르다. 즉 실행 파일과 무관한 실행 간 흔들림이다(E4 6절과 같은 현상).
  - 옵션을 끄면 `engine/audio_gen`·ORT 배치·MCP 도구가 아예 빌드되지 않는다(`if(YR_ENABLE_AUDIO_GEN)`, `#ifdef YR_HAS_AUDIO_GEN`).
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회, 검증 레이어 켬, 다른 GPU 작업 없음): 새(오디오 생성 켬) player p50 **13.55** / p99 17.43, review_cam **13.47** / 15.65 ms, 정상 상태 새 파이프라인 0, 검증 오류 0, **PASS**. 같은 시각 기준 `9ada870` player 13.66 / 17.31, review_cam 13.36 / 14.77 ms, PASS. 렌더가 비트 동일하므로 차이는 실행 간 흔들림이다. [`results/perf_gate_new.txt`](results/perf_gate_new.txt), [`results/perf_gate_base.txt`](results/perf_gate_base.txt)
- 검증 오류(검증 레이어 켬): 게이트·루프 측정의 모든 세션(깨끗한 장면 3 + 루프 12 × 루프·재검증 2)과 오디오 측정 세션 모두 **0**.
- 기존 시험(디버그 `ON` 전체, `build.ps1 -Preset windows-msvc-debug -Test`): 첫 실행 974건 중 939건 통과(6,344 s). 실패 35건 = `third_party_licenses_check`(ORT 고지를 넣기 전에 돌아서 실패, 고지 추가 후 통과) 1건 + 이 작업 트리에 `sdk/ts/node_modules`(tsc·esbuild)가 없어 실패한 스크립트·런타임 시험 34건(E4와 같은 원인). `npm ci` 뒤 `ctest --rerun-failed`로 35건 모두 통과 → **974/974**. 지형 G-Buffer 시험도 통과했다. 릴리스 `yr_audio_gen_tests` 8사례 통과.
- 빌드: 릴리스·디버그 `/W4 /WX` 경고 0. Git Bash에서 빌드 래퍼를 부르면 ccache 런처가 `filesystem error: Cannot convert character sequence`로 죽는다(환경 변수의 비ASCII 값 때문으로 추정). PowerShell에서 부르면 정상이다. 코드 문제는 아니다.
- 라이선스: `python -P scripts/check_third_party_licenses.py` → `OK`(CPM 29 + 추가 4, 고지 38). 추가 고지: microsoft/onnxruntime(MIT, `ThirdPartyNotices.txt` 동봉 의무 명시), hexgrad/Kokoro-82M(Apache-2.0, 온디맨드·미포함), hexgrad/misaki(Apache-2.0, G2P 규칙 파생), mirli-ai/soundbox(MIT, 설계 참고). 검사기에 misaki를 필수 고지로, Kokoro·Mirli를 허용 고아 고지로 등록했다.

## 7. 재현

```powershell
# 빌드(오디오 생성 켬)
cmake --preset windows-msvc-release -DYR_ENABLE_AUDIO_GEN=ON
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
# 스킬
python -P scripts/skills_sync.py; python -P scripts/skills_lint.py
python -P scripts/skill_route_eval.py --router both --model haiku --model sonnet --out docs/experiments/phase_e5/results/routing_eval.json
# 게이트·루프
python -P scripts/quality_gate.py --config scripts/quality_gates/upsilon_core.json
python -P scripts/refine_loop.py --config scripts/quality_gates/upsilon_core.json --defect docs/experiments/phase_e5/defects/over_budget.json
python -P docs/experiments/phase_e5/tools/e5_refine_measure.py --runs 3
# 오디오(첫 실행이 모델을 받음)
python -P docs/experiments/phase_e5/tools/e5_audio_measure.py
# 비트 동일(기준 9ada870 릴리스, 경로 D 에셋 준비 뒤)
python -P docs/experiments/phase_e5/tools/bit_identity.py --base <9ada870 yunreal_player.exe>
python -P docs/experiments/phase_e5/tools/bit_identity.py --base <9ada870 yunreal_player.exe> --only pathd_d12 --reruns 2
```

## 8. 남은 문제

- 한국어 TTS 없음(IMPOSSIBLE 1). ML SFX 없음(IMPOSSIBLE 2, 항목 217 로컬 실증 결과는 9절·IMPOSSIBLE 2-1). 4스레드 고정 RTF 0.34(IMPOSSIBLE 3).
- 품질 게이트 예산이 측정 잡음(±0.1 ms) 근처라 경계에서 판정이 흔들린다. 장면별 예산은 경합 없는 GPU에서 다시 정하는 것이 좋다.
- 시야선 보정은 가림체를 옆으로 미는 한 가지 규칙뿐이라 구조물(벽)이 가리면 고치지 못하고 보고만 한다(카메라 이동 규칙은 없음).
- 라우팅 평가 문항과 스킬을 같은 작성자가 썼다(3절 편향).

## 9. 항목 217 후속 — Stable Audio Open 1.0 로컬 ML SFX 실증(2026-12-22)

- 조건: 오너가 Hugging Face에서 Stability AI Community License에 동의하고 로컬 `hf auth login`을 마친 뒤 진행했다. 토큰은 읽거나 기록하지 않았다. 가중치(`stabilityai/stable-audio-open-1.0` 커밋 `f21265c`, diffusers 형식만 5.0 GB: `transformer` 4.2 GB·`vae` 624 MB·`text_encoder`(T5-base) 439 MB·`projection_model`)는 저장소 밖 임시 폴더에 받았고, 측정이 끝난 뒤 venv·pip 캐시와 함께 지웠다. 원본 `model.ckpt`·`model.safetensors`(각 4.9 GB)는 받지 않았다. 저장소 커밋, 번들, 재배포는 하지 않았다.
- 환경: RTX 3070 Laptop 8 GB(드라이버 621.47), 격리 venv(Python 3.10, torch 2.5.1+cu124, diffusers 0.31.0 `StableAudioPipeline`, transformers 4.46.3), fp16, 100스텝(모델 카드 기본), CFG 7.0, 부정 프롬프트 `low quality, distorted, noise, music`. ONNX 변환은 하지 않았다(아래 결론으로 엔진 경로에 넣을 이유가 없어짐).
- 표본: 절차 레시피 15종(laser·coin·jump·powerup·explosion·hit·click·beep·alarm·whoosh·chime·footstep·wind·rain·impact)마다 영어 프롬프트 1개와 레시피 길이에 맞춘 1~5 s 요청을 넣었다. 시드는 11·23 두 개 → 창 방식마다 **30개**, 모두 60개다. 대조군은 같은 플레이어 세션에서 `audio.generate_sfx`(레시피 키워드, 같은 시드, `max_attempts: 1`, 캐시 끔)로 만든 30개다.
- 창 방식 두 가지:
  - `full` = diffusers 기본. 요청 길이와 상관없이 매번 최대 창(latent 1024 = 47.55 s)을 확산하고 디코드한 뒤 잘라낸다(`pipeline_stable_audio.py`의 `waveform_length = transformer.config.sample_size`).
  - `fit` = 창을 요청 길이로 줄였다(latent를 16의 배수로 올림). `seconds_total` 조건은 그대로다.
- 측정 도구: [`tools/e5_sao_generate.py`](tools/e5_sao_generate.py)(venv, 생성·시간·VRAM) → [`tools/e5_sao_gate.py`](tools/e5_sao_gate.py)(릴리스 `-DYR_ENABLE_AUDIO_GEN=ON` 플레이어의 `audio.verify_wav`) → [`results/sao_measure.json`](results/sao_measure.json). 음조 여부(`tonal`)는 `generate_sfx`가 자기 게이트에 쓰는 키워드 표를 그대로 따랐다.

### 9.1 속도·VRAM

| 항목 | `full`(diffusers 기본) | `fit`(창 = 요청 길이) | 절차 레시피(대조) |
| :--- | ---: | ---: | ---: |
| 클립 1개 생성 p50(최소~최대) | 34.7 s(27.7~43.7) | **8.93 s**(8.61~9.38) | 23.6 ms(최대 94.6) |
| 생성 속도(오디오 초 / 생성 초, 30개 합계) | 0.056 | **0.224** | ≈ 28(28.0 s를 0.99 s에) |
| 10 s 요청, 25 / 50 / 100스텝 | 0.94 / 0.57 / 0.35 | 3.55 / 1.93 / 0.94 | — |
| torch 할당 피크 / 예약 피크 | 5,685 / **8,430 MiB** | 3,094 / 3,450 MiB | — |
| nvidia-smi 사용량 피크(시작 전 대비) | 7,999 MiB(+7,430) | 4,256 MiB(+4,123) | — |
| 모델 로드 | 7.8 s | 3.3 s(디스크 캐시 효과) | — |

- `full`은 예약 피크(8,430 MiB)가 물리 VRAM(8,192 MiB)을 넘는다. Windows 공유 메모리로 넘쳐서야 끝났고, 클립 시간이 27.7~43.7 s로 흔들렸다. 8 GB 한도에서 diffusers 기본 경로는 쓸 수 없다. `fit`은 한도 안에 든다(가중치 fp16 2,621 MiB + 활성값).
- `fit`의 클립 시간은 1 s 요청이든 5 s 요청이든 8.8~9.1 s로 거의 같다. 길이가 아니라 스텝 수(100스텝 × CFG 배치 2, 스텝당 약 87 ms)가 비용을 정한다. 스텝을 25로 줄이면 10 s 요청이 2.8 s(3.55초/초)까지 빨라지지만, 25·50스텝은 청취 비교용으로만 만들었고 게이트 판정은 하지 않았다.
- 절차 레시피와 비교하면 `fit` 100스텝은 클립당 지연이 약 380배(8.93 s 대 23.6 ms), 처리량이 약 1/126이다. 게임 실행 중 즉석 생성에는 쓸 수 없다. 에디터에서 미리 만드는 오프라인 제작 도구로만 의미가 있다.

### 9.2 WAV 품질 게이트(E5 `verify_wav`, 한 번 생성 기준)

| | 원시 출력(모델 출력 그대로) | 피크 정규화(-3 dBFS, 이득만) |
| :--- | ---: | ---: |
| `full` 30개 | 15/30(50%) | 22/30(73%) |
| `fit` 30개 | 7/30(23%) | **23/30(77%)** |
| 절차 레시피 30개 | 첫 시도 **30/30**(내부 원시·완성 이중 게이트) | 저장 파일 **30/30** |

- 원시 출력 실패 코드(60개 합계): `over_level` 34·`overs` 29·`too_loud` 11·`clipped` 10·`mostly_silent` 1. 피크가 풀스케일을 넘는 출력이 많다(최대 2.90 = +9.2 dBFS). 따라서 원시 출력을 그대로 쓸 수 없고, 엔진의 완성 처리(정규화·라우드니스 상한)를 반드시 거쳐야 한다.
- 정규화 뒤에도 남는 실패 15개 중 11개가 `clipped`다. 같은 값이 이어지는 평탄 구간(flat-top)이 최대 253개로, 모델 출력 안에서 이미 잘린 파형이다. 이득을 바꿔도 없어지지 않는다. 그 밖의 실패 코드는 `too_loud` 3(alarm `full`이 -5.1·-5.9 LUFS, laser `fit`이 -7.8 LUFS)·`over_level` 1(click: 샘플 피크 -3 dBFS인데 트루 피크 -0.5 dBTP)·`mostly_silent` 1(click)이다.
- 실패는 프롬프트에 몰린다. explosion과 wind는 창 두 가지 × 시드 두 개 = 4번 모두 `clipped`로 실패했다. 15종 중 한 번이라도 통과한 레시피는 13종이다. 시드를 바꿔 다시 만드는 E5 재생성 루프(최대 3회)는 시드 사이에 독립적인 실패에만 효과가 있으므로, 이 두 종은 고쳐지지 않을 가능성이 높다.
- 플레이어 세션 검증 오류 0.

### 9.3 약관 요지(Stability AI Community License, 2024-07-05판, 저장소 `LICENSE.md`)

- 연구·비상업(취미, 평가·시험 포함) 이용은 무료다.
- 상업 이용은 본인과 계열사의 **연 매출 합계가 미화 100만 달러 미만**일 때만 무료다. 상업 이용 시 https://stability.ai/community-license 에 **등록할 의무**가 있다. 매출이 100만 달러를 넘는 날 라이선스가 **자동 종료**되며, 그 뒤에는 엔터프라이즈 라이선스(Stability AI 재량)가 필요하다. 매출이 모델에서 나왔는지는 따지지 않는다.
- 모델이나 파생물을 제3자에게 배포하면 다음 세 가지가 의무다. 약관 사본, "This Stability AI Model is licensed under the Stability AI Community License, Copyright © Stability AI Ltd. All Rights Reserved" 문구를 담은 Notice 파일, 그리고 관련 웹·UI·문서에 "Powered by Stability AI"를 눈에 띄게 표시하는 것.
- 출력물은 (법이 허용하는 범위에서) 사용자 소유이고, 파생물 정의에서도 빠진다. 생성한 WAV만 게임에 넣는 것은 모델 배포가 아니다. 다만 그 출력을 만든 행위가 상업 목적이면 위 매출 조건과 등록 의무가 적용된다.
- 다음도 의무다. AUP(허용 이용 정책)와 수출 통제법을 지켜야 하고, 출력물로 다른 기반 생성 모델을 학습하거나 개선하면 안 된다. Stability AI를 상대로 지식재산 소송을 내면 라이선스가 종료된다. Stability AI가 위반을 이유로 해지하면 모델과 파생물을 삭제해야 한다.
- 이 요지는 법률 자문이 아니다. 상업 출시 전에는 오너가 최신 약관을 직접 확인해야 한다.

### 9.4 결론

- **엔진 백엔드로 넣지 않는다.** 근거는 세 가지다. (1) 8 GB에서 쓸 수 있는 `fit` 경로도 클립당 8.9 s, 0.22초/초로 절차 레시피보다 두 자릿수 이상 느리다. (2) 한 번 생성의 게이트 통과율이 77%로 절차 레시피(100%)에 못 미치고, 2종(explosion·wind)은 4번 모두 실패한다. (3) 약관이 매출 조건부(100만 달러 이상이면 자동 종료)이고 상업 이용 등록 의무가 있다. 가중치를 번들하면 Notice·표시 의무가 생기며, 1.2B 파라미터에 5 GB라 엔진 배포물에 넣기에도 맞지 않는다.
- 엔진 코드, CMake 옵션, MCP 도구는 바꾸지 않았다. 추가한 것은 `docs/experiments` 아래 측정 스크립트 2개와 결과 JSON뿐이다. 이 스크립트는 빌드·시험·배포 대상이 아니고 엔진이 불러 쓰지도 않는다. 렌더·성능 경로는 그대로다.
- 다시 쓸 수 있는 자리: 오너가 매출 조건과 등록을 받아들인다면, 에디터 밖 오프라인 제작 도구로 후보 WAV를 여러 개 만들고, E5 게이트(정규화 후)로 걸러 사람이 고르는 방식이 현실적이다. 결과 WAV는 일반 에셋으로 커밋하고 모델은 계속 로컬에만 둔다. 이때도 `fit` 창, 정규화·라우드니스 상한, 프롬프트별 재시도 상한이 필요하다.
- 청취용 WAV(기존 파일 유지, 추가만): `C:\Users\yph20\AppData\Local\YunReal\phase_e5_shots\audio\`
  - `ml_full_<레시피>.wav`·`ml_fit_<레시피>.wav` 각 15개: 시드 11, 피크 정규화, 32비트 float. 비교 대상은 같은 폴더의 절차 SFX `sfx_*`·`proc_*`다.
  - `ml_sweep_{full,fit}_rain10s_{25,50,100}steps.wav`: 10 s 비, 스텝 수 비교, 원시 출력.

```powershell
# 재현(가중치·venv는 저장소 밖, 끝나면 삭제)
hf download stabilityai/stable-audio-open-1.0 --local-dir <w> --include "model_index.json" "projection_model/*" "scheduler/*" "text_encoder/*" "tokenizer/*" "transformer/*" "vae/config.json" "vae/diffusion_pytorch_model.safetensors"
<venv>\python -I docs/experiments/phase_e5/tools/e5_sao_generate.py --weights <w> --out docs/experiments/phase_e5/out/audio_ml --window full
<venv>\python -I docs/experiments/phase_e5/tools/e5_sao_generate.py --weights <w> --out docs/experiments/phase_e5/out/audio_ml --window fit
python -P docs/experiments/phase_e5/tools/e5_sao_gate.py
```
