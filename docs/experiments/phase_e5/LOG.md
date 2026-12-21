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
| ML SFX | 상업 이용 확인 또는 로컬 전용 | 상업 이용 가능한 후보 0개 → 받지 않음(IMPOSSIBLE 2). 절차적 레시피 15종으로 대체 |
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

- 한국어 TTS 없음(IMPOSSIBLE 1). ML SFX 없음(IMPOSSIBLE 2). 4스레드 고정 RTF 0.34(IMPOSSIBLE 3).
- 품질 게이트 예산이 측정 잡음(±0.1 ms) 근처라 경계에서 판정이 흔들린다. 장면별 예산은 경합 없는 GPU에서 다시 정하는 것이 좋다.
- 시야선 보정은 가림체를 옆으로 미는 한 가지 규칙뿐이라 구조물(벽)이 가리면 고치지 못하고 보고만 한다(카메라 이동 규칙은 없음).
- 라우팅 평가 문항과 스킬을 같은 작성자가 썼다(3절 편향).
