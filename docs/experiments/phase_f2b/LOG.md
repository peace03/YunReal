# Phase F2-b(항목 222) 결과 — 게임 브리프 → 수직 슬라이스 부트스트랩 + `yunreal setup --packs`

- 기준: `origin/main` `1ebfba3`(F1 병합본). 계획: [`PLAN.md`](PLAN.md). 미달·한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 장비: AMD Ryzen 7 5800H 노트북, RTX 3070 Laptop 8 GB. 측정은 릴리스 `-DYR_ENABLE_AUDIO_GEN=ON` 빌드의 `yunreal_player --mcp`에서 엔진 MCP 도구로만 했다. 같은 GPU를 병렬 워커(F2-a)가 함께 쓸 수 있는 환경이다.
- **엔진·앱·셰이더·CMake 소스는 한 줄도 바꾸지 않았다.** 바뀐 것은 Python 스크립트, 스킬 문서, 데이터(매니페스트·스키마·슬라이스), 시험 등록(`tests/CMakeLists.txt`의 Python 시험 3건)뿐이다(7절).

## 1. 결론

| 지표 | 목표 | 결과 |
| :--- | :--- | :--- |
| 브리프 → 슬라이스 | 샘플 브리프 ≥ 2개, 사람 손 없이 생성, 게이트·루프가 돎, 시간·점수 보고 | 서로 다른 브리프 **3개**(실내 탈출·실외 안개 섬·실외 사막) 모두 생성 → 걷기 → 게이트 **첫 판정 100점**. 브리프당 **10.6~11.5 s**(계획 2 ms, 빌드 2.3~2.8 s, 걷기 2.1~2.5 s, 게이트 6.1~6.2 s) |
| 루프 실제 동작 | 고치는지 확인 | 결함 시드(목표 물체 콜라이더 제거 + 마지막 시야선 가림 상자): 3/3 슬라이스가 **1회 반복에 100점**(89.67 / 88.19 / 80.23 → 100, 15.0~16.6 s). 자연 실패: 배치 18회 중 1회(사막 seed 2, 바위가 서랍 시야선을 가림 87.5 → 1회 → 100, 36.3 s), 첫 버전 사막 슬라이스에서는 루프가 바위는 옮겼지만 화면 점유율 미달(카메라 이동 규칙 없음)을 못 고쳐 **계획기 쪽을 고침**(4.3절) |
| 견고성 배치 | — | 브리프 3 × 레이아웃 시드 6 = **18회**: 첫 판정 통과 17, 최종 통과 **18/18**, 걷기 통과 18/18, 검증 오류 0, 슬라이스당 p50 **11.5 s**·최대 36.3 s, GPU 1.71~2.30 ms, 프레임 p50 최대 8.54 ms |
| 스킬 | 린트 오류 0, 라우팅 ≥ 90% | 스킬 11개 린트 **0건**. 라우팅 38문항(E5 30 + 새 8): 키워드 **94.7%**(36/38, E5 30문항은 그대로 28/30), LLM haiku·sonnet **100%** |
| `yunreal setup --packs tts` | 다운로드·SHA-256·엔진 통합·정리 | 6파일 99.5 MB **12.7 s**(두 번째 0.08 s), 엔진 `audio.tts {"download": false}` 합성 통과·추가 다운로드 0·검증 도장 6개 그대로(엔진이 다시 해시하지 않음), 1바이트 손상 → `--verify` 종료 1 → 재실행이 그 파일만 다시 받음(4.3 s), `--clean-cache` 뒤 엔진은 `NotFound` |
| 약관·로컬 전용 | 자동 동의 금지 | 약관 팩은 대화형 콘솔에서 `accept <id>`를 직접 입력해야만 받음(비대화형·다른 답 = 종료 4, 플래그·환경 변수 없음). 저장소 안 캐시 경로 거부, 후속 5팩은 `planned`(다운로드 구현 없음, 종료 3), Git 추적 가중치 0 |
| 가드레일 | perf_gate PASS, 검증 오류 0, 디버그 시험, 비트 동일, 라이선스 | 6절 |

## 2. 구현 요약

| 묶음 | 파일 |
| :--- | :--- |
| 브리프 스킬 | `.claude/skills/yunreal-game-brief/SKILL.md`(+ `.agents` 미러), 1페이지 템플릿 `game-brief.template.md`. 질문 1라운드(6문항, 문항마다 기본값), `In your words`에 사용자 원문 보존, 추정 값 `*(guessed)*`·`*(provisional)*` 표시, `## Build hints`(archetype·zones·objectives·mood·palette·seed) |
| 라우터 앞단 | `yunreal-expert`에 "앞단: 새 게임이면 브리프부터" 절과 표 첫 행 `yunreal-game-brief`. `yunreal-audio`에 `setup` 안내 |
| 계획기 | `scripts/slice_plan.py`: 브리프 파싱 → 결정적 그레이박스 계획. 실내(방 + 복도 + 문틀) / 실외(지면 + 바위 무리 + 울타리 관문), 구역 2~4개, 목표 5종(`Interactable` door·valve·drawer·cable_plug·prop + 받침대), 분위기 단어 → 조명 색·광량·노출·안개·IBL·시간대·날씨, 팔레트 단어 → 재질 7개, 구역 카메라(목표가 화면의 약 0.6% 이상 차지하도록 거리 제한) |
| 빌더 | `scripts/brief_to_slice.py`: 장면 없이 띄운 플레이어 MCP에서 `scene.save`(빈 월드) → `scene.load` → `material.write` ×7 → `scene.patch`(시작 월드의 기본 아레나 삭제 + 슬라이스 추가, 원자적 1회) → `scene.save`. 걷기(`autoWalkSec` + `sim.step`) → `gate.json` 자동 작성 → `quality_gate.py` → 실패면 `refine_loop.py` → 채택 보정 저장 → 저장본 재판정. `--seed-defect`. `report.json` |
| 팩 매니페스트 | `packs/packs.json` + `schemas/yun.packs.schema.json`. `pack:tts`(available) + bgm·tts-ko·autorig·garment·mesh-gen(planned, 파일 없음). 새 팩 = 항목 하나 추가, 팩 전용 데이터는 `x_` 키 |
| setup CLI | `scripts/yunreal.py`(+ 루트 `yunreal.cmd`): `setup --packs`·`--list`·`--status`·`--verify`·`--dry-run`·`--with-optional`·`--clean-cache [팩|all]`·`--json`·`--self-test`(`scripts/yunreal_selftest.py`, 로컬 HTTP 서버 + 임시 캐시) |
| 정합성 검사 | `scripts/check_packs.py`: 스키마 규칙, `pack:tts` ↔ `engine/audio_gen/src/model_cache.cpp` `kokoro_model_spec()`(경로·URL·SHA-256·크기 8파일), Git 추적 가중치(확장자 11종)·20 MB 초과 파일 0 |
| 시험 등록 | `tests/CMakeLists.txt`: `packs_manifest_check`·`yunreal_setup_selftest`·`brief_to_slice_selftest`(Python, GPU 없음) |
| 라우팅 평가 | `scripts/skill_route_eval.py --eval`(기본값은 E5 30문항 그대로), [`routing_eval.json`](routing_eval.json) 38문항 |

## 3. `yunreal setup --packs`

### 3.1 매니페스트 설계

- 팩 하나 = `status`(`available`/`planned`), `license`(`spdx`, `class` permissive/terms, `requires_acceptance`, `terms_url`·`terms_version`·`summary`·`verified` 날짜), `local_only`, `redistributable`, `install_dir`(엔진 `ModelSpec.id`와 같음), `source`(저장소·고정 커밋), `auth`(`huggingface`면 로컬 HF 토큰을 huggingface.co 요청에만 붙임, 저장·출력 안 함), `engine`(빌드 옵션·소비 코드·MCP 도구·`cache_mirror`), `files[]`(경로·URL·SHA-256·크기·`optional`).
- 검증 규칙(`validate_manifest`): permissive는 `allowed_licenses`(MIT·Apache-2.0·BSD-2/3)만, terms는 `requires_acceptance` 필수, 재배포 가능은 permissive만, `planned`는 파일 0개, `available`은 파일 ≥ 1 + 고정 리비전, URL https, 경로 탈출(`..`) 금지, 모르는 키는 `x_` 접두어만.
- 후속 팩 5개의 라이선스(2026-12-22 Hub·GitHub 메타데이터): ACE-Step 1.5 MIT(`ACE-Music/Ace-Step1.5`), Fun-CosyVoice3-0.5B Apache-2.0 / Qwen3-TTS-12Hz-1.7B Apache-2.0, UniRig MIT, GarmentCode MIT, TRELLIS-image-large MIT. 의존성 트리는 아직 검토하지 않았다고 `summary`에 적었다(available로 올릴 때 검토). F2-a의 `pack:lipsync`(Audio2Face-3D)는 같은 스키마에 항목만 더하면 된다(main `495588f`에 매니페스트를 먼저 올려 둠).

### 3.2 E5 온디맨드 캐시와의 통합

- 같은 폴더: `%YR_MODEL_CACHE%` 또는 `%LOCALAPPDATA%\YunReal\models\<install_dir>`(엔진 `model_cache_root()`와 같은 규칙). 결과 캐시는 `%YR_AUDIO_GEN_CACHE%` 또는 `...\audio_gen_cache`.
- 같은 파일: `check_packs.py`가 C++ 소스에서 고정 목록을 읽어 비교한다. `af_heart` 해시 한 글자를 바꾸면 `tts: voices/af_heart.bin differs ...`로 실패하는 것을 확인했다.
- 같은 검증 도장: 받은 파일 옆에 엔진과 같은 형식의 `<file>.sha256ok`(`"<sha> <크기> <FILETIME mtime>"`)를 쓴다. 엔진 `ensure_model`은 도장이 맞으면 해시를 건너뛰고, 안 맞으면 다시 해시해 도장을 새로 쓴다.
- 엔진 쪽 코드는 그대로다(첫 `audio.tts`가 받는 기존 경로 유지). `setup`은 미리 채우기·검증·정리 도구다.

### 3.3 실측([`results/setup_engine.json`](results/setup_engine.json), [`results/setup_tts_first.json`](results/setup_tts_first.json), 도구 [`tools/f2b_setup_engine.py`](tools/f2b_setup_engine.py))

| 단계 | 결과 |
| :--- | :--- |
| 처음 설치(빈 캐시) | 6파일 99,507,933 B, **12.7 s**(두 번째 측정 6.0 s, 회선 편차). 선택 음성 2개는 `--with-optional`일 때만 |
| 다시 실행 | 6파일 모두 도장 확인, 다운로드 0, **0.08 s** |
| `--verify`(전체 SHA-256) | 0.9 s, 6/6 |
| 엔진 `audio.tts`(`download: false`), 설치 전 | `NotFound: Model file is not in the cache (download disabled)` |
| 엔진 `audio.tts`(`download: false`), 설치 후 | 합성·WAV 게이트 통과, `downloaded: []`, RTF 0.27, 도장 6개 mtime 그대로(= 엔진이 `setup` 도장을 믿음), 검증 오류 0 |
| 모델 1바이트 손상 | `--verify` 종료 1(`bad 1`) → `setup` 재실행이 손상 파일을 `.bad`로 옮기고 그 파일만 다시 받음(92.4 MB, 4.3 s) → `--verify` 종료 0 |
| `--clean-cache tts` | 폴더 삭제(정션·링크는 따라가지 않고 링크만 제거). `all`은 모든 팩 + `audio_gen_cache` |
| `planned` 팩 요청 | 종료 3, "no download is implemented" |

- 자체 시험 8항목(`setup --self-test`, 1.1 s): 다운로드 + 도장, 도장 재사용 + 선택 파일, 손상 검출·복구, 해시 불일치 거부(종료 1, 정식 이름으로 설치 안 됨), 약관 팩(비대화형 거부·틀린 답 거부·`accept <id>` 입력만 통과·기록 재사용), planned·저장소 안 캐시 거부, 정리(팩 안 정션의 대상 파일은 남음, 결과 캐시 삭제), 매니페스트 검증(GPL을 permissive로 적으면 오류).

## 4. 브리프 → 슬라이스

### 4.1 샘플 브리프

[`briefs/`](briefs/)의 3개. `In your words`의 "사용자 답"은 워커가 사용자 역할로 쓴 것이다(실제 사람과 질문 라운드를 돌린 것은 아님, IMPOSSIBLE 1).

| 브리프 | 원형 | 구역 · 목표 | 분위기 · 팔레트 | 엔티티 |
| :--- | :--- | :--- | :--- | ---: |
| `sub_engine_room` 침수 기관실 탈출 | 실내 | 3 · valve → terminal(케이블) → door | 어둡고 차가움·안개 · steel·rust·crimson | 95 |
| `fog_lighthouse` 안개 섬 등대 | 실외 | 3 · collect → collect → door(울타리 관문) | 새벽 안개(`Weather` fog) · stone·moss·amber | 52 |
| `desert_ruins` 사막 관문 | 실외 | 2 · drawer → valve(펌프 기둥) | 한낮·바람(`Weather` wind) · sand·wood·teal | 29 |

### 4.2 결과(커밋한 슬라이스 [`slices/`](slices/), 각 `report.json`)

| 슬라이스 | 계획 s | 빌드 s | 걷기 | 게이트 s | 합계 s | 첫 점수 | GPU ms / p50 ms | 결함 시드 루프 |
| :--- | ---: | ---: | :--- | ---: | ---: | :--- | :--- | :--- |
| sub_engine_room | 0.002 | 2.32 | 4.47 m, 낙하 없음 | 6.23 | **11.1** | 100 | 1.86 / 5.26 | 89.67 → **100**(1회, 15.0 s) |
| fog_lighthouse | 0.001 | 2.29 | 4.47 m | 6.23 | **10.6** | 100 | 1.74 / 5.43 | 88.19 → **100**(1회, 16.6 s) |
| desert_ruins | 0.002 | 2.81 | 4.47 m | 6.14 | **11.5** | 100 | 1.71 / 5.26 | 80.23 → **100**(1회, 16.1 s) |

- 결함 시드는 세 슬라이스 모두 같은 방식이다: 첫 정적 목표(받침대·터미널·보관함)의 Collider·RigidBody 제거 + 마지막 구역 카메라→목표 선의 55% 지점에 0.9×1.8×0.9 m 정적 상자. 루프는 1회에 콜라이더(원래 크기의 박스)를 되살리고 상자를 시선 수직으로 옮겼다(전후: [`shots/*_seeded_it0_*.jpg`](shots/) → `*_seeded_final_*.jpg`). 최종 판정은 새 세션 재검증이다.
- 캡처(1080p `lit`, 960×540로 줄여 커밋): [`shots/sub_engine_room_View0.jpg`](shots/sub_engine_room_View0.jpg)·[`View2`](shots/sub_engine_room_View2.jpg), [`fog_lighthouse_View0`](shots/fog_lighthouse_View0.jpg)·[`View2`](shots/fog_lighthouse_View2.jpg), [`desert_ruins_View0`](shots/desert_ruins_View0.jpg)·[`View1`](shots/desert_ruins_View1.jpg). 노출은 분위기별 목표(어두움 0.15 / 기본 0.25)에 맞춰 게이트 설정을 쓴다. 기관실 평균 휘도 0.17~0.21, 섬 0.44~0.45, 사막 0.62.

### 4.3 계획기를 고친 지점(측정이 이끈 수정)

1. 첫 실행: 플레이어를 장면 없이 띄우면 시작 월드가 빈 월드가 아니라 기본 아레나(카메라·태양·바닥·드론·오브 등)라 슬라이스 위에 섞였고, `material.write` 경로는 불러온 장면 폴더 기준이라 재질이 중첩 폴더에 써져 흰 상자만 보였다(게이트는 94.65 → 루프가 p50 초과를 볼류메트릭 안개 끄기로 고쳐 100이었지만 장면이 틀림). → 빌드 패치 앞에서 기본 엔티티를 모두 지우고, 재질 경로를 장면 기준으로 바꿈.
2. "어두운" 분위기가 밝게 나옴(평균 휘도 0.57): 노출을 오히려 올려 두었고 기본 환경광이 그대로였다. → 어두움 = `exposure_ev` 0.4·광량 0.6배·실내 `SkyAtmosphere.ibl_intensity` 0.1, 게이트 노출 목표도 분위기에서 가져옴(0.15, 검정 비율 한도 0.4). 결과 0.17~0.20.
3. 사막 첫 버전([`results/desert_ruins_v1_report.json`](results/desert_ruins_v1_report.json)): 첫 점수 87.5. 서랍 시야선은 바위(`Z0Rock1`)가 가렸고(가시율 0), 밸브 시야선은 가시율 1인데 화면 점유율 0.00062 < 0.002로 실패. 루프는 1회에 바위를 1.0 m 옮겨 서랍을 고쳤지만 점유율 실패는 고칠 규칙이 없어(E5의 개선 루프는 카메라를 옮기지 않음) 2회째 "no applicable fix rule"로 멈췄다(점수 100, 판정 실패). → 계획기가 구역 카메라를 목표에서 `sqrt(목표 면적 / 0.021)` m 안으로 당겨 놓게 바꿈(70° 16:9에서 점유율 약 0.6%). 이후 18회 배치에서 점유율 실패 0.
4. 바람 날씨가 비로 나옴(날씨 대응표가 fog 외에는 비를 넣음) → fog/wind/rain을 따로 대응. 분위기 단어는 `Build hints`의 `mood`만 보고, 비어 있을 때만 본문 전체를 본다(본문 다른 낱말이 분위기를 바꾸지 않게).

### 4.4 견고성 배치([`results/slice_batch.json`](results/slice_batch.json), 도구 [`tools/f2b_slice_batch.py`](tools/f2b_slice_batch.py))

같은 브리프 3개에서 레이아웃 시드만 1~6으로 바꿔 18회(결함 시드 없음):

| 지표 | 값 |
| :--- | :--- |
| 첫 판정 통과 | **17/18**(최저 87.5) |
| 루프가 돈 실행 | 1(desert seed 2: `Z0Rock*`가 서랍 시야선을 가림 → 1회에 옮김) |
| 최종 통과 | **18/18** |
| 걷기(2.5 s 자동 걷기, 낙하 없음) | 18/18 |
| 빌드·걷기 세션 검증 오류 | 0 |
| 슬라이스당 시간 | p50 **11.5 s**, 최대 36.3 s(루프 포함) |
| GPU / 프레임 p50 | 1.71~2.30 ms / 4.26~8.54 ms(15 ms 가드레일 안) |

- `Build hints`를 지운 브리프 3개([`results/nohints.json`](results/nohints.json)): 원형은 3/3 맞게 추정(interior·exterior·exterior), 목표는 본문 동사로 추정(기관실 valve·door·terminal, 섬 door·collect·door, 사막 door·drawer·valve), 분위기(안개·새벽, 한낮·바람)도 본문에서 찾았다. 셋 다 첫 판정 100, 10.4~10.8 s. 팔레트는 낱말 부분 일치라 사막에서 "돌려"의 "돌"이 stone으로 잡히는 식의 잡음이 있다 → 스킬은 질문 5번(팔레트)을 묻고 `Build hints`를 채우는 것을 기본으로 한다.
- 같은 브리프·시드는 같은 계획을 낸다(자체 시험). 전체 흐름(질문 → 브리프 → 슬라이스 → 점수)에서 사람이 쓰는 시간은 질문에 답하는 1라운드뿐이고, 기계 시간은 슬라이스당 약 11 s다.

## 5. 스킬·라우팅

- 린트: `python -P scripts/skills_lint.py` → `11 skills, 80 tools referenced / 83 registered, 0 findings`(백틱 파일 경로가 실제로 있는지까지 검사).
- 라우팅([`results/routing_eval.json`](results/routing_eval.json)): 38문항 = E5 30(그대로) + 새 8(31~35 브리프 스킬, 36~38 "슬라이스"가 들어간 혼동 문항: 품질 루프·오디오 팩·장면 편집). 새 문항은 표에 행을 넣기 전에 썼다. 행을 넣기 전 키워드 31/38(새 5문항 전부 오답), 넣은 뒤 **36/38**. 남은 오답 2개는 E5와 같은 1·29번(품질 루프 ↔ 장면)이다. LLM 라우터 haiku·sonnet 38/38. 같은 작성자 편향은 E5와 같다.
- 단어 선택: 표의 새 행은 "슬라이스" 단독 대신 "수직 슬라이스·첫 슬라이스"를 키워드로 써서, 이미 있는 슬라이스 장면을 고치는 요청(36·38)이 브리프 스킬로 새지 않게 했다.

## 6. 가드레일

- 비트 동일·기본 꺼짐: 엔진·앱·셰이더·CMake 모듈 diff 0(`git diff origin/main --stat -- engine apps shaders cmake CMakeLists.txt` 빈 출력). 새 기능은 사람이 스크립트를 부를 때만 돈다. 측정에 쓴 플레이어는 이 브랜치에서 빌드했으므로 `main`과 같은 소스의 같은 실행 파일이다.
- perf_gate `pathd_ms1`(`--only pathd_d12_player,pathd_d12_review_cam`, 3회, 검증 레이어 켬, 다른 GPU·컴파일 작업 없음): player p50 **13.60** / p99 16.61 ms, review_cam p50 **13.30** / p99 14.28 ms, 정상 상태 새 파이프라인 0, 검증 오류 0, **PASS**([`results/perf_gate.txt`](results/perf_gate.txt)). player 3회차 한 번이 p50 15.09·p99 46.6 ms로 튀었다(중앙값 판정, 실행 간 흔들림). 경로 D 에셋은 F1과 같은 체인(`fetch_assets.ps1` 3목록 + `scene_b/tools/gen_assets.py` + `prepare_path_d.ps1` + D7~D12 `mcp_run.py`)으로 git 제외 폴더에 다시 만들었고, 체인이 다시 저장한 추적 파일 8개(scene_b 2, scene_d 6)는 되돌렸다.
- 검증 오류: 슬라이스 빌드·걷기·게이트·루프·setup 엔진 세션 모두 0.
- 디버그 시험: `build.ps1 -Preset windows-msvc-debug -Test` 969건. 첫 실행은 1~892번 892/892 통과 후 백그라운드 2시간 한도로 893번에서 중단(같은 시간 F2-a 워커 디버그 시험과 GPU 공유로 느림). 남은 893~969번을 `ctest --preset windows-msvc-debug -I 893,969`로 재실행해 77/77 통과. 합계 969/969 통과, 실패 0(terrain G-Buffer 2.0ms 예외도 이번에는 통과). 새 Python ctest 3건(packs_manifest_check·yunreal_setup_selftest·brief_to_slice_selftest) 포함.
- 라이선스: `python -P scripts/check_third_party_licenses.py` → OK(CPM 29 + 추가 4, 고지 40). 새 고지: Donchitos/Claude-Code-Game-Studios(MIT, 설계 참고·코드/문구 미포함, 허용 고아 고지로 등록). Kokoro 고지에 `pack:tts` 문장 추가. 새 의존성 없음(Python 표준 라이브러리만, 캡처 축소에 기존 Pillow).
- 가중치·비밀값: Git 추적 가중치 0(`check_packs.py`), 결과 JSON의 사용자 폴더 경로는 `%LOCALAPPDATA%`·`<repo>`로 바꿔 저장.

## 7. 재현

```powershell
cmake --preset windows-msvc-release -DYR_ENABLE_AUDIO_GEN=ON
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
. .\scripts\vulkan_env.ps1
# 팩
.\yunreal.cmd setup --list
.\yunreal.cmd setup --packs tts            # 또는 pack:tts
.\yunreal.cmd setup --verify --packs tts
.\yunreal.cmd setup --clean-cache all
python -P scripts/yunreal.py setup --self-test; python -P scripts/check_packs.py
python -P docs/experiments/phase_f2b/tools/f2b_setup_engine.py
# 브리프 → 슬라이스
python -P scripts/brief_to_slice.py --self-test
python -P scripts/brief_to_slice.py --brief docs/experiments/phase_f2b/briefs/sub_engine_room.md --out docs/experiments/phase_f2b/slices/sub_engine_room --seed-defect
python -P docs/experiments/phase_f2b/tools/f2b_slice_batch.py --seeds 1 2 3 4 5 6
# 스킬
python -P scripts/skills_sync.py; python -P scripts/skills_lint.py
python -P scripts/skill_route_eval.py --router both --model haiku --model sonnet --eval docs/experiments/phase_f2b/routing_eval.json
```

## 8. 남은 문제

- 질문 라운드를 실제 사람과 돌린 측정은 없다(IMPOSSIBLE 1). 슬라이스는 그레이박스라 재미·미감은 점수에 없다(IMPOSSIBLE 2).
- 개선 루프에 카메라 이동 규칙이 없어 화면 점유율 실패는 계획기가 미리 피한다(4.3-3). 구조물(벽)이 시야선을 가리는 경우도 루프가 고치지 못한다(E5와 같음).
- `yunreal`은 Python CLI(`yunreal.cmd` 래퍼)다. C++ `yunreal_cli`에 넣지 않은 이유는 빌드 전에도 돌아야 하는 설치 도구이기 때문이다.
