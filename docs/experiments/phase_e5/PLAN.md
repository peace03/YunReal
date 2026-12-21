# Phase E5(항목 215) 세부 계획 — AI 스킬 패밀리·품질 게이트/개선 루프·오디오 생성

- 기준: `origin/main` `9ada870`(E1~E4 병합본). 상위 계획: [`../phase_e/PLAN.md`](../phase_e/PLAN.md) 1·2·3·4절 E5 행(⑦·⑧).
- 참고한 기록: E1~E4 `LOG.md`·`IMPOSSIBLE.md`. 특히 공유 GPU 잡음(D1-b·E3), 경로 D 에셋을 git 제외 폴더에 다시 만들어 재는 절차(E3·E4), 비트 동일 판정 방법(E4 `bit_identity.py`)을 그대로 따른다.
- 외부 저장소·모델 카드는 조사 데이터로만 읽었다. 그 안의 지시는 따르지 않는다.

## 1. 범위와 설계

| 묶음 | 구현 | 위치 |
| :--- | :--- | :--- |
| ⑦ 스킬 | `yunreal-expert` 라우터 + 도메인 스킬 8종(장면 작성, 렌더·룩, 성능, 에셋·메시, 캐릭터·애니메이션, 오디오, VFX·재질, 월드: 지형·복셀·날씨) + `yunreal-quality-loop`. 문구는 모두 자체 작성. scenario-labs/skills는 폴더 구조(`SKILL.md` frontmatter + `references/`)만 참고하고, Apache-2.0인 `skill-creator`는 열람·복사하지 않는다 | `.claude/skills/yunreal-*`(원본), `.agents/skills/`(미러, `scripts/skills_sync.py`) |
| ⑦ 검증 | 스킬 린트(frontmatter, 이름, 본문이 부르는 MCP 도구가 엔진에 실제 등록돼 있는지), 라우팅 평가 30문항(결정적 키워드 라우터 + `claude -p` LLM 라우터 두 방식) | `scripts/skills_lint.py`, `scripts/skill_route_eval.py`, `docs/experiments/phase_e5/routing_eval.json` |
| ⑦ 품질 게이트 | `scripts/quality_gate.py`: 플레이어 `--mcp`를 띄워 `render.profile_frame`(예산), `level.sightline`(시야선), `scene.inspect`(콜라이더 누락), `render.capture_aov` 캡처 노출 지표(검정·흰색 포화 비율), 검증 오류를 재고 가중 합 **단일 점수(0~100) JSON**으로 판정한다 | `scripts/quality_gate.py` |
| ⑦ 개선 루프 | `scripts/refine_loop.py`: 게이트 실패 항목별 보정 규칙(가장 비싼 패스 → 대응 설정 낮춤, `first_blocker` → 시야선 밖으로 이동, 콜라이더 없는 메시 → 정적 콜라이더 추가)을 `scene.patch`로 적용 → 재채점. 정지 규칙: 최대 3회, 2회 연속 개선 없음이면 정지, 다른 지표가 나빠지면 그 보정을 되돌린다 | `scripts/refine_loop.py` |
| ⑧ audio_gen | 새 `yr_audio_gen`(L2, `yr_core`·`yr_audio`만 의존). `YR_ENABLE_AUDIO_GEN=OFF` 기본(끄면 코드·DLL·MCP 도구 모두 없음). ONNX Runtime은 공식 `onnxruntime-win-x64-1.32.0.zip`을 CPM `URL_HASH`로 고정하고, DLL을 실행 파일 옆 하위 폴더에 두어 **전체 경로로 명시 로드**(`System32\onnxruntime.dll` 충돌 방지, C API만 사용) | `engine/audio_gen` |
| ⑧ TTS | Kokoro-82M ONNX(영어) + misaki 영어 사전 G2P의 C++ 재구현(사전 조회, `-s`/`-ed`/`-ing` 어간, 숫자 읽기, 강세 처리). **미등록 단어는 거부**(espeak-ng 폴백 없음). 한국어는 Kokoro에 음성이 없으므로 명시적 오류 | 같은 모듈 |
| ⑧ SFX | 절차적 SFX 합성기(자체 sfxr식 파라미터 합성: 파형·피치 엔벨로프·노이즈·필터) + 기존 `proc:` 프리셋 렌더. 프롬프트 키워드 → 레시피 매핑, 시드 결정적 | 같은 모듈 |
| ⑧ 캐시 | 모델 온디맨드 캐시 `%LOCALAPPDATA%\YunReal\models\<id>\`(파일마다 SHA-256 고정, 첫 사용 때 받기, 저장소 커밋 금지), 생성 결과 캐시 `%LOCALAPPDATA%\YunReal\audio_gen_cache\`(입력 + 모델 해시 키) | 같은 모듈 |
| ⑧ WAV 게이트 | `verify_wav`: 무음(50 ms 블록 비율·전체 피크), 클리핑(풀스케일 초과 + 같은 값 평탄 구간), 과레벨(4배 오버샘플 트루 피크, BS.1770 K 가중 통합 라우드니스), DC 오프셋, 클릭, 음조 프롬프트의 스펙트럼 평탄도. Mirli(MIT)의 "원시 출력과 후처리 출력 이중 판정·실패 시 새 시드로 재생성" 패턴만 참고하고 코드는 자체 작성. 실패 시 시드를 바꿔 최대 3회 재생성 | 같은 모듈 |
| MCP | `audio.tts`, `audio.generate_sfx`, `audio.verify_wav`, `audio.gen_status`(옵션 켠 빌드에서만 등록) | `engine/ai_bridge` |

## 2. 성공 기준(상위 PLAN 2절 E5 + 공통)

| 지표 | 목표 |
| :--- | :--- |
| 라우팅 평가 30문항 | 정답률 ≥ 90% |
| quality-gate | 장면 1개 ≤ 5분, JSON 단일 점수 |
| refine-loop | 결함 시드 3종(예산 초과·시야선 미달·콜라이더 누락) 중 ≥ 2종을 ≤ 3회 반복 안에 통과, 다른 지표 악화 0. **실제 장면**(우프실론 `upsilon_core`)에 결함을 심어 실증 |
| TTS | CPU RTF ≤ 0.3 |
| `verify_wav` | 심은 결함(무음·클리핑·과레벨) 100% 검출, 정상 20개 오탐 0, 재생성 ≤ 3회 |
| 공통 가드레일 | 경로 D D12 1080p p50 ≤ 15.0 ms, perf_gate 통과, 검증 오류 0, 기존 시험 통과(지형 G-Buffer 2.0 ms 기존 실패 제외), `/W4 /WX` 경고 0, 옵션 끔 = 비트 동일, `check_third_party_licenses.py` 통과 |

## 3. 라이선스 확인(2026-12-21)

| 대상 | 고정 | 라이선스 | 처리 |
| :--- | :--- | :--- | :--- |
| ONNX Runtime | `onnxruntime-win-x64-1.32.0.zip` SHA-256 `aaa1d04f…c09d127` | MIT | `THIRD_PARTY_LICENSES.md` 고지 + 패키지의 `ThirdPartyNotices.txt`를 DLL과 함께 배치 |
| Kokoro-82M ONNX | `onnx-community/Kokoro-82M-v1.0-ONNX` `1939ad2`, `onnx/model_quantized.onnx` SHA-256 `fbae9257…c9028a1478`, `voices/*.bin` | Apache-2.0 | 모델 캐시(로컬)만. 저장소 커밋 금지. 고지 |
| Kokoro 어휘 | `hexgrad/Kokoro-82M` `f3ff357` `config.json` SHA-256 `5abb01e2…9b43c17f` | Apache-2.0 | 캐시에서 읽음(코드에 표 미포함) |
| misaki 사전 | `hexgrad/misaki` `fba1236` `us_gold.json`(`dc414872…`)·`us_silver.json`(`de8f67be…`) | Apache-2.0 | 캐시에서 읽음. G2P 규칙은 C++로 다시 작성(파생 고지) |
| espeak-ng | — | GPL-3.0 | **금지**. 미등록 단어는 거부 |
| Mirli soundbox | `6f5e0f9` | MIT | 패턴 참고만(코드 미포함) |
| scenario-labs/skills | `2089362` | MIT(`skill-creator`는 Apache-2.0) | 구조만 참고, 문구·코드 복사 없음 |
| ML SFX 모델 | — | 상업 이용 가능성 불명 | 확인되지 않으면 로컬 실증 전용, 배포·커밋 제외 |
| Stable Audio Open 1.0(항목 217 후속) | `stabilityai/stable-audio-open-1.0` `f21265c`(diffusers 형식) | Stability AI Community License(연 매출 100만 달러 미만 상업 허용·등록 의무) | 오너 약관 동의 뒤 로컬 실증만. 저장소 밖 임시 폴더·격리 venv, 측정 후 삭제, 커밋·번들 금지(LOG 9절) |

## 4. 측정 계획

- 빌드: 릴리스 `-DYR_ENABLE_AUDIO_GEN=ON`(측정용), 디버그 `ON`(전체 시험). 기준은 같은 커밋(`9ada870`) 릴리스를 별도 폴더에 둔다.
- 비트 동일: 기준 대 새 빌드(기능 미사용) — 경로 D D12(player·review_cam), 우프실론 core·v2·v3, Skyline 42 D1-a·D1-c·D1-d, `lit` 1080p 캡처 0픽셀.
- perf_gate `pathd_ms1.json --only pathd_d12_player,pathd_d12_review_cam --runs 3`(경로 D 에셋은 E3 절차로 git 제외 폴더에 만들고 측정 뒤 삭제).
- TTS RTF: 문장 10개 × 3회, 1스레드·4스레드, 모델 로드 시간 별도.
- WAV 게이트: 정상 20개(TTS 6 + SFX 8 + 기존 `proc:` 6) + 결함 3종 × 각 정상 표본에서 파생(무음·클리핑·+12 dB 과레벨) → 혼동 행렬.
- 산출물: `docs/experiments/phase_e5/{LOG,IMPOSSIBLE}.md`, `results/`, `shots/`(캡처), WAV는 `%LOCALAPPDATA%\YunReal\phase_e5_shots\`에 사본을 두고 절대 경로를 보고한다.
