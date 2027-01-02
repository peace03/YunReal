# tools/nanolize_guard — 워커 자가검증·회귀 차단·실패 로그 압축 도구

NVlabs/nanolize(Apache-2.0)에서 워커 자가검증·기준선 회귀 차단·실패 단언 압축 패턴만 YunReal용으로 경량 선별 구현한 Python 표준 라이브러리 전용 도구입니다(네트워크·LLM API·외부 프로세스·파일 삭제 없음).

## 구성

1. `baseline_guard.py` — 입력 파일 SHA-256 지문 + 메트릭 기준선 회귀 차단(`scripts/perf_gate.py`의 `perf_gate_summary.json` 및 `scripts/quality_gate.py`의 `gate.json` 직접 인식). 종료 코드: 0=통과, 1=회귀·누락·지문 불일치, 2=비교 가능한 지표 없음(`no_metrics_found`).
   ```powershell
   python -P tools/nanolize_guard/baseline_guard.py snapshot --metrics base.json --out baseline.json --input config.json
   python -P tools/nanolize_guard/baseline_guard.py check --baseline baseline.json --current cur.json --input config.json --require-unchanged-inputs
   ```
2. `assertion_feedback.py` — pytest/unittest/Catch2 실패 로그에서 비교 단언만 상한(`MAX_CASES=5`, `MAX_LINE=300`, `MAX_DETAIL=6`)으로 추출하고 ANSI·메모리 주소·절대 경로를 정화.
   ```powershell
   python -P tools/nanolize_guard/assertion_feedback.py test_fail.log --format text
   ```
3. `author_selfcheck.py` — 테스트를 실행하지 않는 정적 사전 점검(Python 구문 컴파일, 비전달 디렉터리 `build/`·`dist/`·`vendor/` 파일 탐지, 과장된 단일 행 경고, 공개 저장소 로컬 경로·비밀키 패턴 점검).
   ```powershell
   python -P tools/nanolize_guard/author_selfcheck.py tools/nanolize_guard --strict-warnings
   ```

## 단위 테스트

```powershell
python -P -m unittest discover -s tools/nanolize_guard/tests -p "test_*.py" -v
```
