# Phase F2-b(항목 222) 계획 — 게임 브리프 → 수직 슬라이스 부트스트랩 + `yunreal setup --packs`

- 기준: `origin/main` `1ebfba3`(F1 병합본). 앞선 기록: [`../phase_e5/LOG.md`](../phase_e5/LOG.md)·[`IMPOSSIBLE.md`](../phase_e5/IMPOSSIBLE.md), [`../phase_f1/LOG.md`](../phase_f1/LOG.md)·[`IMPOSSIBLE.md`](../phase_f1/IMPOSSIBLE.md).
- 병렬 워커: F2-a가 같은 매니페스트에 `pack:lipsync`(Audio2Face-3D) 항목을 더한다. 이 작업은 스키마와 `pack:tts`만 만들고 lipsync 항목은 넣지 않는다.

## 1. 설계

| 묶음 | 내용 | 위치 |
| :--- | :--- | :--- |
| ① 브리프 스킬 | `yunreal-expert` 앞단 스킬. 1라운드 질문(한 메시지에 6문항, 답이 없으면 기본값 + `(guessed)` 표시) → 1페이지 `game-brief.md`(템플릿) → 슬라이스 빌드 → 점수 보고 → 브리프 고쳐 재실행. Claude-Code-Game-Studios(MIT)의 "한 페이지 브리프·추정 표시·첫 빌드" 패턴만 참고하고 문구·에이전트는 가져오지 않는다(49개 에이전트 설치 없음) | `.claude/skills/yunreal-game-brief/`(+ `.agents` 미러), `yunreal-expert` 라우팅 표 |
| ① 슬라이스 빌더 | `brief_to_slice.py`: 브리프 파싱 → 결정적 계획(실내/실외 원형, 구역 2~4개, 핵심 동사 → 상호작용 물체(문·밸브·서랍·소품·케이블), 분위기 → 조명·안개·날씨·시간대, 팔레트 → 재질) → **엔진 MCP만으로** 장면 조립(`scene.save`·`scene.load`·`material.write`·`scene.patch`·`scene.save`) → 품질 게이트 설정 자동 작성(구역 카메라→목표 시야선, 캡처, 예산) → `quality_gate.py` → 실패면 `refine_loop.py` → 보고 JSON(단계별 시간·점수) | `scripts/brief_to_slice.py`, `scripts/slice_plan.py` |
| ② 팩 매니페스트 | `packs/packs.json`(스키마 `schemas/yun.packs.schema.json`). 팩마다 상태(`available`/`planned`), 라이선스(SPDX·분류·약관 URL·동의 필요 여부), `local_only`·`redistributable`, 설치 폴더(엔진 `ModelSpec.id`와 같음), 파일(경로·URL·SHA-256·크기·선택 여부), 엔진 연결(빌드 옵션·MCP 도구). 후속 팩(bgm ACE-Step 1.5, tts-ko CosyVoice3/Qwen3-TTS, autorig UniRig, garment GarmentCode, mesh-gen TRELLIS)은 `planned` 예시 항목만(파일 없음, 다운로드 구현 없음) | `packs/packs.json`, `schemas/yun.packs.schema.json` |
| ② `yunreal setup` | `yunreal setup --packs tts[,…]`: 온디맨드 다운로드(`.part` → SHA-256 확인 → 이동), 엔진과 같은 캐시(`%YR_MODEL_CACHE%` 또는 `%LOCALAPPDATA%\YunReal\models\<id>`)와 같은 검증 도장(`.sha256ok`)을 써서 엔진이 다시 해시하지 않게 함. `--list`·`--status`·`--verify`·`--dry-run`·`--clean-cache [팩|all]`(E5 결과 캐시 `audio_gen_cache` 포함, 링크·정션은 따라가지 않고 rmdir). 약관 동의가 필요한 팩은 요지·URL을 보여 주고 **대화형 입력으로만** 동의(플래그·환경 변수 자동 동의 없음), 저장소 안 캐시 경로 거부 | `scripts/yunreal.py`, `yunreal.cmd` |
| ② E5 통합 | `pack:tts` 파일 목록 = `kokoro_model_spec()`(URL·SHA-256·크기). 둘이 어긋나면 `check_packs.py`가 실패. 엔진 코드는 바꾸지 않는다(기존 온디맨드 경로 그대로, `setup`은 미리 채우기) | `scripts/check_packs.py` |

## 2. 성공 기준

| 지표 | 목표 |
| :--- | :--- |
| 브리프 → 슬라이스 | 서로 다른 샘플 브리프 ≥ 2개가 사람 손 없이 장면을 만들고 게이트·루프가 돈다. 브리프당 전체 시간과 게이트 점수(처음 → 최종)를 보고. 루프가 실제로 고치는지 결함 시드 1종 이상으로 확인 |
| 스킬 | `skills_lint.py` 오류 0, 라우팅 평가(E5 30문항 + 새 문항) 키워드 라우터 ≥ 90% |
| setup | `pack:tts` 실제 다운로드·SHA-256 통과, 엔진 `audio.tts`(`download: false`)가 그 캐시로 합성, 손상 파일 검출, `--clean-cache`로 0바이트 남김, 약관 팩 비대화형 거부 |
| 가드레일 | perf_gate PASS(1080p p50 ≤ 15.0 ms, 경로 D 13.2~13.7 ms), 검증 오류 0, 디버그 시험 통과(지형 G-Buffer 2.0 ms 기존 실패 제외), 새 기능은 스크립트·데이터라 끄면(안 부르면) 엔진 결과 비트 동일, 라이선스 검사 통과 |

## 3. 측정·산출물

- `results/`: 슬라이스 보고 JSON(브리프별), setup 실측(다운로드 시간·크기·검증), 라우팅 평가, perf_gate 출력. `shots/`: 슬라이스 캡처. 슬라이스 장면은 `slices/<이름>/`에 커밋(장면·재질·게이트 설정, 수십 KB).
- 미달은 킬하거나 [`IMPOSSIBLE.md`](IMPOSSIBLE.md)에 정량 근거로 기록. 가중치·캐시·빌드 폴더는 끝나면 삭제.
