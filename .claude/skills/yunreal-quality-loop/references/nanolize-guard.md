# 워커 자가검증·기준선 회귀 차단·실패 단언 압축 (`tools/nanolize_guard/`)

기존 게이트(`scripts/perf_gate.py`, `scripts/quality_gate.py`, `scripts/skills_lint.py`)와 중복하지 않고 앞·뒤 단계에 이어 붙이는 경량 오프라인 도구(원본 패턴: NVlabs/nanolize, Apache-2.0).

## 1. 기준선 지문·회귀 차단 (`baseline_guard.py`)

- **기준선 스냅샷**: `perf_gate_summary.json` 또는 `quality_gate` 결과 JSON과 입력 설정 파일의 SHA-256 지문을 고정한다.
  ```powershell
  python -P tools/nanolize_guard/baseline_guard.py snapshot --metrics base.json --out baseline.json --input config.json
  ```
- **회귀 판정**: 현재 결과 JSON(`perf_gate_summary.json`, `gate.json` 직접 입력 가능)을 비교해 `p50_ms`·`p99_ms`·`gpu_ms`·`missing`·`black_frac`·`errors` 등이 오르거나 `score`·`visible_fraction` 등이 내려가면 종료 코드 1, 비교 가능한 지표를 하나도 못 찾으면 종료 코드 2로 실패한다(`--require-unchanged-inputs`로 입력 파일 변조·미측정 지문도 차단).
  ```powershell
  python -P tools/nanolize_guard/baseline_guard.py check --baseline baseline.json --current cur.json --input config.json --require-unchanged-inputs
  ```

## 2. 실패 단언 압축 (`assertion_feedback.py`)

- 수백~수천 줄의 pytest/unittest/Catch2 실패 로그를 통째로 읽지 않고, 비교 단언만 상한(`MAX_CASES=5`, `MAX_LINE=300`, `MAX_DETAIL=6`)으로 추출해 ANSI·메모리 주소·절대 경로를 정화한다.
  ```powershell
  python -P tools/nanolize_guard/assertion_feedback.py fail.log --format text
  ```

## 3. 정적 워커 자가검증 (`author_selfcheck.py`)

- 테스트를 실행하지 않고 커밋·제출 전에 변경 경로를 1차 점검한다: Python AST 구문 검사, 비전달 디렉터리(`build/`·`dist/`·`vendor/`), 과장된 단일 행(>200자 경고), 공개 저장소 로컬 경로·비밀키 패턴.
  ```powershell
  python -P tools/nanolize_guard/author_selfcheck.py <변경 경로> --strict-warnings
  ```
