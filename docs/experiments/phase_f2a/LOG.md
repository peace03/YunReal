# Phase F2-a(항목 221) 기록 — C++23 코루틴·52 블렌드셰이프 얼굴 재생기·립싱크 팩

- 계획: [`PLAN.md`](PLAN.md). 미달·불가: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 수치 원본: [`results/`](results/). 캡처: [`shots/`](shots/)(원본 사본 `C:\Users\yph20\AppData\Local\YunReal\phase_f2_shots\`).
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 릴리스(`windows-msvc-release`) 빌드. 별도 표기가 없으면 수치는 릴리스 기준이다.

## 결론

| 범위 | 판정 | 핵심 수치 |
| :--- | :--- | :--- |
| `engine/coro`(`yr_coro`, Layer 1) | 채택 | 대기 1만 개 idle tick p50 0.0001 ms, 매 프레임 깨우는 프로세스 1000개 tick p50 0.046~0.067 ms(재개 1회 50~71 ns), 취소 시 프레임 RAII 해제 검증 |
| `engine/facial`(`yr_facial`, Layer 2) | 채택 | ARKit 52 중 51개 절차 셰이프(정점 2967개), 52채널 전부 누적 54~82 µs, 캐릭터 프레임당 갱신 약 0.02 ms, 끔 = 기존 렌더 0픽셀 |
| `pack:lipsync`(A2F-3D v2.3 Mark 오프라인 베이크) | 채택(선택 팩) | DirectML 오디오 1초당 433~458 ms, VRAM +666~673 MB(최대 979/8192 MB), 런타임 부하는 키프레임 샘플링뿐 |
| 음소→비짐 폴백(자체 구현) | 채택(기본 경로) | 오디오 1초당 8.8~11.5 ms(A2F의 약 1/45), 양순음 닫힘 적중 0.86~1.0(A2F 0.71~1.0) |
| Audio2Emotion(오디오→감정 자동) | 중단(게이트) | HF 로그인·NVIDIA 약관 동의 필요, 우회하지 않음 — `IMPOSSIBLE.md` 2 |

## 1. 코루틴 `engine/coro`

설계: 지연 시작 `Task<T>`(대칭 전이), 게임 스레드 `Scheduler`(프레임·시간 최소 힙, `until` 술어 목록), `async`는 Taskflow `JobSystem` 워커에서 돌고 다음 `tick`에 게임 스레드로 돌아온다. `when_all`·`race`는 자식 프로세스이며 부모를 취소하면 자식도 취소된다. 취소는 코루틴 프레임을 파괴하므로 모든 지역 변수 소멸자가 불린다(예외 없음). 수명은 `CancelToken`, `LifetimeAnchor`/`LifetimeRef`, `alive` 술어로 확인하고, 세대 번호와 대기 순번으로 오래된 대기 항목을 버린다. `tick(dt)`는 스케줄러 자체 `time_scale`을 곱한다.

ue5coro(landelare/ue5coro)는 **설계만** 참고했다(코드 복사 없음). 과제 문서는 MIT라고 적었지만 실제 라이선스는 BSD-3-Clause-Clear다(커밋 `d57fa1c` 확인). 복사한 코드가 없으므로 `THIRD_PARTY_LICENSES.md`에 참고 고지만 넣었다.

시험(`tests/unit/coro_facial/test_coro.cpp`, 11개): 프레임 대기는 tick마다 정확히 한 번 재개, 시간 대기는 게임 시간·`time_scale`을 따름, 중첩 반환값과 1만 단계 체인에서 스택 넘침 없음, 취소 시 모든 프레임 RAII, 실행 중인 자신 취소는 재개 끝으로 미룸, 부모 취소가 join 자식으로 전파, `CancelToken`·소유자 소멸, `until`, 스케줄러 소멸 시 남은 프레임 전부 파괴(누수 0), `async`는 워커에서 돌고 tick 스레드에서 재개.

비용(`[coro-bench]`, 릴리스):

| 동시 프로세스 | 매 프레임 재개 tick p50 / p99 | 재개 1회 | 대기만(깨울 것 없음) tick p50 |
| ---: | ---: | ---: | ---: |
| 1 | 0.0001 / 0.0002 ms | 100 ns | 0.0001 ms |
| 100 | 0.0042 / 0.0063 ms | 42 ns | 0.0001 ms |
| 1000(MCP `coro.bench`) | 0.046 / 0.077 ms | 50 ns | — |
| 10000 | 0.93 / 3.17 ms | 93 ns | 0.0001 ms |

- 1만 개 수치는 디버그 전체 시험이 같은 기계에서 돌던 때 측정했다(잡음 포함). 1만 개가 **동시에 매 프레임** 깨는 경우는 1 ms를 넘으므로 그 규모에서는 프레임 대기 대신 시간·조건 대기를 쓴다. 대기만 하는 프로세스는 개수와 상관없이 비용이 사실상 0이다.
- 노출:
  - 런타임 MCP `coro.status` / `coro.cancel`(id·name·all) / `coro.bench` / `coro.demo`.
  - `coro.demo`는 지연 → 워커 비동기 클립 로딩 → `facial.play` → `race(대사 끝, 클립 길이+0.25 s, timeout_s)` → 정지 → 종료 순서로 돈다. 엔티티가 사라지면 `alive`가 거짓이 되어 자동 취소된다.
  - 스크립트(QuickJS)는 `ctx.coro.nextFrame(n)` / `wait(s)` / `until(fn)` / `cancelAll()` / `pending()` 을 쓴다. Promise이며 엔진 `step_update` 시계를 따른다. 대기가 없으면 tick 호출도 없다. 엔티티 스크립트가 떨어지면 대기도 버린다. `sdk/ts/yunreal.d.ts`에 `ScriptCoro`를 추가했다.
- 시뮬 연결: 고정 스텝 끝(`advance_weather` 뒤)에 `tick_coro(fixed_dt/scale, scale)`, 일시정지 스텝에서는 `time_scale 0`. 첫 `coro.*` 호출 전에는 `CoroRuntime`이 없다(기본 꺼짐).

## 2. 얼굴 `engine/facial`

- ARKit 52 이름은 애플 문서 순서를 따른다. 좌우 짝도 표로 정의했다.
- 블렌드셰이프는 희소 집합(정점 인덱스 + 델타)으로 저장한다.
- 클립 `*.yfacial.json`:
  - Glaze 형식이다. 트랙은 `channel` + `keys:[[t,v],...]`, 감정 키는 `{t,emotion,strength}`이다.
  - 탐욕적 키 감소로 182키를 79키로 줄이고, 최대 오차는 0.0076이다.
- 레이어 재생기 `FacialPlayer`:
  - 레이어별로 채널 마스크·가중치·페이드를 둔다.
  - 자동 깜빡임이 있다.
  - 최종 가중치는 클램프한다.
- 절차 셰이프: D1-a 캐릭터(MPFB2 hm08 CC0)에는 블렌드셰이프가 없다. 그래서 머리 메시의 입·눈 경계 루프에서 랜드마크를 찾아 셰이프 51개를 변위장으로 만들었다. `tongueOut`은 혀 메시가 없어 비어 있다.
  - 대상 정점(합집합) 2967개 / 머리 정점 4069개.
  - 최대 변위 35.4 mm, 좌우 대칭 오차 1.16 mm, 생성 50 ms.
  - 립 간격: 중립 0.45 mm, `jawOpen` 26.1 mm, `jawOpen+mouthClose` 1.72 mm(입 다문 턱 벌림이 성립한다).
- 스키닝 연결:
  - 모프 델타(바인드 공간)를 정점의 LBS 선형부 Σwⱼ·Mⱼ로 돌린다. 그 결과를 D1-b 소프트 조직 임베딩 경로(`set_soft_embedding`/`set_soft_offsets`, 모델 공간 오프셋)에 넣는다.
  - 이렇게 하면 스키닝 전 모프와 수학적으로 같다. 렌더러·셰이더는 바꾸지 않았다.
  - 시험에서 희소 누적이 밀집 기준과 같음을 확인했다.
- 비용:
  - 52채널 전부 누적 54~82 µs.
  - 캐릭터 갱신(재생기 + 누적 + 모프 오프셋 + 업로드)은 프레임당 약 0.02 ms(`facial.status` `update_ms`)다.
  - 첫 사용 때 셰이프 생성 50 ms와 임베딩 파이프라인 생성이 한 번 든다. 이 시간은 `load_ms`로 분리해 집계하고(캡처 세션 86 ms), 프레임 시간에는 넣지 않았다.
- MCP:
  - `facial.status`.
  - `facial.play`(clip·layer·weight·페이드·loop·start_s·speed·mask).
  - `facial.set`(weights·viseme·emotion/strength·mask·stop·clear·auto_blink_s).
  - `facial.bake_lipsync`.
  - 경로 인자는 `allowed_path_roots`(없으면 쓰기 루트 + cwd + 장면 폴더) 안으로 제한한다.
- 기본 꺼짐:
  - 첫 `facial.*` 호출 전에는 얼굴 상태도, 임베딩도 없다.
  - `facial.set {"clear":true}`는 임베딩을 지우고 상태를 초기화한다.
  - 판정은 `results/shots.json`에 있다. 기준 플레이어(변경 전 빌드) 대비 중립 프레임 0픽셀, "얼굴을 한 번도 안 켬" vs "joy 후 clear" 0픽셀(서로 다른 세션 2개 비교).

## 3. 립싱크 `pack:lipsync`(A2F-3D) vs 폴백

### A2F-3D v2.3 Mark 오프라인 베이크(`packs/lipsync/tools/a2f_bake.py`)

- 라이선스:
  - SDK(`NVIDIA/Audio2Face-3D-SDK`, 커밋 `1ca0f02`)는 MIT다. 파이프라인(오디오 창, 감정 벡터, 스킨 애니메이터 평활·마스크, 블렌드셰이프 BVLS 풀이)을 읽고 Python으로 다시 썼다. 코드는 복사하지 않았다.
  - 가중치(HF `nvidia/Audio2Face-3D-v2.3-Mark`, 리비전 `5451728`)는 NVIDIA Open Model License다. 게이트가 아니어서 로그인 없이 받을 수 있다.
  - 가중치는 MIT/Apache/BSD가 아니므로 로컬 캐시(`%LOCALAPPDATA%\YunReal\models`)에만 두고 Git에 넣지 않았다. `packs/packs.json` 항목에는 `requires_acceptance: true`, SHA-256, 크기를 고정했다.
- 재현한 세부:
  - 오디오 16 kHz, 프레임 중심 8320샘플 창 × 1.3.
  - 감정 입력 26차원 = 암묵 감정 DB 행 + 명시 감정 10종.
  - 스킨 = 1.1·(계수@셰이프) − 눈감김·0.06 − 입벌림 보정, 2차 지수 평활(상단 0.001 s / 하단 0.0023 s), 상·하 얼굴 시그모이드 마스크(하단 강도 1.4).
  - 블렌드셰이프 풀이 = 정면 마스크 정점 10085개에서 L1·L2·시간·대칭 정규화를 둔 BVLS(0..1). Cholesky 후 `scipy lsq_linear`로 푼다.
- 성능(문장 3개, 오디오 1.94~2.76 s, `results/lipsync.json`):

| 경로 | 오디오 1초당 | 추론 | BVLS 풀이 | 세션 생성 | VRAM |
| :--- | ---: | ---: | ---: | ---: | ---: |
| DirectML | 433~458 ms(첫 실행 1669 ms, DML 컴파일) | 0.56~0.70 s | 0.53~0.59 s | 0.9~1.4 s | +666~673 MB, 최대 979 MB / 8192 MB |
| CPU | 768~873 ms | 1.16~1.60 s | 0.53~0.61 s | 0.39~0.44 s | +0~23 MB |

- RTX 3070 8 GB 제약은 여유가 크다(최대 12%). 결과물 클립은 34~40트랙, 863~1108키다.

### 폴백(자체 구현, `facial.bake_lipsync`)

- 입력은 Kokoro G2P 음소(`audio.tts` 결과의 `phonemes`)와 WAV다(RIFF PCM 16/24/32·float32, 모노로 다운믹스).
- 음소를 비짐 클래스로 바꾼다. 정렬은 오디오 에너지·유성음 특징 위 Viterbi DP로 하고, 휴지를 찾는다. 동시조음은 지배도(dominance) 평활로 처리한다.
- 결과는 ARKit 가중치와 에너지 기반 턱 변조다. 감정 키를 넣을 수 있다.
- ML·GPL이 없다(espeak-ng 미사용).
- 성능: 오디오 1초당 8.8~11.5 ms(정렬 12~20 ms 포함). 17~22트랙, 253~282키다.

### 정량 비교(우리 메시 위 립 간격, A2F를 기준으로)

두 클립을 같은 절차 셰이프에 적용한 뒤(셰이프가 선형이므로 간격 = 중립 간격 + Σ 가중치·셰이프별 간격 변화) 윗·아랫입술 경계 루프 사이 거리(립 간격, 중립 0.45 mm 기준)를 30 fps로 잰다. 양순음 닫힘은 p/b/m 음소 구간 중앙 프레임의 간격 < 2 mm 비율이다.

| 문장 | 목소리·감정 | 간격 상관 r | 간격 MAE | 최적 지연(r) | 평균 간격 A2F / 폴백 | 최대 간격 A2F / 폴백 | 양순음 닫힘 A2F / 폴백 | 유성 구간 입 모양 코사인 | 턱 r |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| l1 | af_heart 중립 | 0.143 | 2.79 mm | 1프레임(0.163) | 3.03 / 2.14 mm | 12.6 / 6.8 mm | 0.71 / 0.86(7개) | 0.483 | 0.18 |
| l2 | am_michael joy 0.8 | 0.241 | 3.08 mm | 4프레임(0.369) | 0.52 / 2.92 mm | 7.5 / 6.7 mm | 1.0 / 1.0(3개) | 0.70 | 0.278 |
| l3 | af_heart fear 0.7 | 0.443 | 4.13 mm | 2프레임(0.609) | 5.98 / 3.62 mm | 17.0 / 9.1 mm | 1.0 / 1.0(2개) | 0.691 | 0.625 |

해석:

- 두 방식의 상관은 낮다(r 0.14~0.44, 지연 보정 시 0.16~0.61). 원인은 셋이다.
  1. A2F는 목소리에서 입 모양 진폭을 크게 뽑는다. 최대 간격이 폴백의 1.4~1.9배다.
  2. 감정 입력에 따라 평균 개구도가 크게 바뀐다. l2 joy에서 A2F 평균 간격은 0.52 mm로, 입술을 붙인 미소 쪽이다.
  3. A2F는 무음 구간에서도 jawRight 편향(평균 약 0.19)과 입술 오므림을 남긴다. 이 편향은 SDK 동작과 같다. 원인은 Mark 메시 평균 셰이프가 블렌드셰이프 중립과 최대 0.82 cm 다르기 때문이며, 그 차이가 풀이에 들어간다.
- 입 모양 정확도의 핵심인 양순음(p/b/m) 닫힘은 폴백이 A2F와 같거나 낫다(12개 중 폴백 11, A2F 10). 폴백은 음소를 알고 정렬하므로 닫힘을 보장한다. A2F는 오디오만 보고 판단해 l1에서 2개를 놓쳤다.
- 시각(`shots/f2a_lipsync_l1_a2f_vs_fallback.jpg`, `..._l3_...`)으로 보면 A2F가 더 크고 둥근 모음 입 모양과 표정 동반 움직임(볼·입꼬리)을 만든다. 폴백은 작고 정확한 열림·닫힘이다.
- 판정:
  - 기본 경로는 폴백이다. A2F보다 약 45배 빠르고, 모델·VRAM·약관 동의가 없고, 양순음 정확도가 같거나 높다.
  - A2F는 선택 팩이다. 표현력(진폭·감정 동반)이 필요한 컷신 대사에 쓴다.
  - "A2F를 정답"으로 둔 상관 지표만 보면 폴백이 미달처럼 보인다. 이 판단 근거는 `IMPOSSIBLE.md` 1에 정리했다.

## 4. 시각 확인

캡처 장면은 `samples/skyline42/skyline42_f2a_face.yun.scene.json`이다. D1-a 안드로이드 캐릭터 Speaker를 FaceCam(fov 26)으로 찍었다. 도구는 `tools/capture_shots.py`이다.

| 파일 | 내용 |
| :--- | :--- |
| `f2a_neutral_vs_joy.jpg` | 중립 vs joy 감정 전/후 |
| `f2a_emotions.jpg` | 중립·joy·anger·sadness·amazement·fear·disgust |
| `f2a_visemes.jpg` | 비짐 클래스별 입 모양 |
| `f2a_neutral_vs_speech_a2f.jpg` | 중립 vs A2F 발화 프레임 |
| `f2a_lipsync_l1_a2f_vs_fallback.jpg`, `f2a_lipsync_l3_a2f_vs_fallback.jpg` | 같은 시각 A2F vs 폴백(speed 0으로 고정) |

절대경로: `C:\Users\yph20\AppData\Local\YunReal\phase_f2_shots\`(위 6개, 승인 전 삭제 금지).

## 5. 가드레일

- 빌드: 릴리스 `yr_runtime`·`yunreal_player`·`yunreal_cli`·`yr_coro_facial_tests`·`yr_scene_script_tests` 모두 `/W4 /WX` 경고 0.
- 새 시험:
  - `yr_coro_facial_tests` 19개 케이스 3889개 단언 통과. 그중 `[runtime]`은 GPU 없이 MCP 경로 가드·베이크·데모·취소·벤치를 돈다.
  - `yr_scene_script_tests` 75개 케이스 1678개 단언 통과(`ctx.coro` 포함).
- 디버그 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 986개 전부 통과. 첫 실행(2시간 백그라운드 한도에서 911번째에 끊김)에서 #891 "streaming 11: cell-load frame < 3 ms" 1건이 실패했다. 같은 시각 다른 워커(F2-b)가 GPU 시험을 함께 돌린 경합 때문이며, 단독으로 다시 돌려 통과했다. 911~986은 `ctest -I 911,986`으로 이어서 돌려 76개 전부 통과했다. 지형 G-Buffer 예산 시험(#821, 기존 실패 항목)도 이번에는 통과했다.
- perf_gate(`pathd_ms1`, `--only pathd_d12_player,pathd_d12_review_cam --runs 3`, 검증 레이어 켬): **PASS**([`results/perf_gate_new.txt`](results/perf_gate_new.txt)). 새 빌드 player p50 **13.26** / p99 14.19 ms, review_cam **13.24** / 14.07 ms. 정상 상태 새 파이프라인 0, 검증 오류 0, 힙 할당 p99 5570(기준과 같음). 같은 세션의 변경 전 기준 빌드는 player 13.58 / 17.33, review_cam 13.30 / 14.47 ms, PASS([`results/perf_gate_base.txt`](results/perf_gate_base.txt)). 경로 D 에셋은 F1과 같은 체인(`fetch_assets.ps1` 3목록 + `gen_assets.py` + `prepare_path_d.ps1` + D7~D12)으로 Git 제외 폴더에 다시 만들어 쟀고 지웠다. 체인이 다시 저장한 장면 파일 8개는 되돌렸다.
- 기본 꺼짐 비트 동일: 기준 플레이어 대비 0픽셀, 켬→clear 대비 0픽셀(`results/shots.json`). 기존 장면은 `facial.*`/`coro.*`를 부르지 않으므로 새 코드 경로를 타지 않는다.
- 라이선스: `python -P scripts/check_third_party_licenses.py` OK(CPM 29 + 고아 고지 4, 고지 42). 새 코드 의존성은 없다(QuickJS·Taskflow·Glaze 기존). A2F 가중치·Kokoro 가중치는 Git 밖에 둔다.
- 문서: `docs/architecture/00-overview.md`에 `yr_coro`(Layer 1)·`yr_facial`(Layer 2)을 추가했다. 스킬 `yunreal-character-anim`에 얼굴·립싱크·컷신 절차를 추가했다(`scripts/skills_lint.py` 통과).

## 6. 남은 문제

- `audio.tts`는 캐시 적중 시 `phonemes`를 비워서 돌려준다(기존 `generate.cpp` 동작). 폴백 베이크에는 음소가 필요하므로 지금은 `use_cache:false`로 우회한다. 캐시에 음소를 같이 저장하는 수정이 필요하다(이 작업 범위 밖, 오디오 모듈).
- 같은 캐릭터에서 D1-b 소프트 조직을 켜면 얼굴 모프가 막힌다(같은 오프셋 버퍼를 쓴다). 상태에 `blocked`로 표시된다. 둘을 합치려면 오프셋 합성 단계가 필요하다.
- 절차 깜빡임(`eyeBlink*`)은 닫히지만 눈꺼풀 주름에 음영 결함이 보인다. 셰이프가 경계 루프 기반 가우시안 변위라서 생기는 문제다. 감정 셰이프(특히 anger·sadness)는 미세해서 FaceCam 근접에서만 구분된다.
- 한 세션에서 연속 캡처한 프레임끼리는 시간 누적 상태 때문에 약 21.9만 px가 다르다. 그래서 기본 꺼짐 판정은 세션 2개를 따로 띄워 비교했다.
- A2F-3D v3.0(확산형, 725 MB)은 시도하지 않았다. v2.3으로 8 GB 제약·속도를 확인했고, v3.0은 확산 반복으로 베이크 시간이 더 길다.
- Audio2Emotion(오디오→감정 자동 추정)은 게이트라 받지 않았다(`IMPOSSIBLE.md` 2). 감정은 수동(`--emotion`, `facial.bake_lipsync emotion`)으로 준다.

## 7. 재현

```powershell
# 빌드·시험
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release   # YR_ENABLE_AUDIO_GEN=ON 이면 audio.tts 포함
build/windows-msvc-release/tests/unit/coro_facial/yr_coro_facial_tests.exe "[coro-bench],[facial-shapes],[facial]"
# 셰이프 덤프(립 간격 비교용): YR_F2A_DUMP_SHAPES=<파일> 로 [facial-shapes] 실행
# 립싱크 실험(TTS → 폴백 + A2F DML/CPU → 비교): A2F 가중치는 packs/lipsync/README.md 절차로 로컬 캐시에
python -P docs/experiments/phase_f2a/tools/f2a_lipsync.py --shapes <덤프 파일>
# 캡처·기본 꺼짐 판정
python -P docs/experiments/phase_f2a/tools/capture_shots.py --base-exe <기준 yunreal_player.exe>
# 성능 가드레일(경로 D 에셋은 phase_f1 LOG의 체인으로 다시 만든다)
python -P scripts/perf_gate.py scripts/perf_budgets/pathd_ms1.json --only pathd_d12_player,pathd_d12_review_cam --runs 3
```
