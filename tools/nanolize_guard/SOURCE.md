# 원본 출처

- 원본: [NVlabs/nanolize](https://github.com/NVlabs/nanolize/tree/7971439b6313599fa9c301d46d97ddc61fea6276)
- 확인한 커밋: `7971439b6313599fa9c301d46d97ddc61fea6276`
- 라이선스: [Apache License 2.0](LICENSE) (Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES)

## 선별 파생 내역 및 변경 사실 (Apache-2.0 Section 4(b))

통째 도입하지 않고 아래 3개 모듈의 핵심 패턴만 YunReal에 맞게 새로 경량 구현·수정했습니다.

- `baseline_guard.py` (원본 `nanolize/baseline_guard.py` 참고·파생):
  - 입력 파일 SHA-256 지문 및 `unmeasured`/`complete` 판정 패턴을 유지하고, YunReal `perf_gate.py`/`quality_gate.py` JSON 출력과 연동되는 기준선 회귀 차단 CLI(`snapshot`/`check`)로 경량화했습니다.
  - 원본의 내부 job/interpreter probe 의존성을 제거했습니다.
- `assertion_feedback.py` (원본 `nanolize/assertion_feedback.py` 참고·파생):
  - `MAX_CASES=5`, `MAX_LINE=300`, `MAX_DETAIL=6`, ANSI/주소/절대경로 정화, `from_difference` 슬라이싱 패턴을 유지하고 pytest/unittest/Catch2 로그용 독립 CLI로 경량화했습니다.
  - 원본의 JS/vitest/Jest/job-record 의존성을 제거했습니다.
- `author_selfcheck.py` (원본 `nanolize/author_selfcheck.py` 참고·파생):
  - 정적 구문 검사, `undelivered` 디렉터리 검출, `overlong_code_lines` 경고 패턴을 유지하고 공개 저장소용 로컬 경로·비밀키 정적 점검을 추가했습니다.
  - 원본의 `subprocess.run`(자식 임포터·Node `tsc`)과 `os.remove`/`unlink` 파일 삭제 로직을 모두 제거했습니다.

## 라이선스 및 보안 점검

- 원본 루트 `LICENSE`는 Apache-2.0이며 루트 `NOTICE` 파일은 없습니다.
- `nano-code2video/harness/NOTICE`에 기재된 제3자 데이터(CMU mocap, Barlow OFL, MakeHuman CC0, Poly Haven CC0)는 가져오지 않았습니다.
- 선별 참조한 `nanolize/{baseline_guard,assertion_feedback,author_selfcheck}.py`는 모두 `SPDX-License-Identifier: Apache-2.0`이며, `nano-code2video/skill/references/{cpp,blender,audio}.md`에도 타 라이선스 혼합이 없습니다.
- 구현된 3개 스크립트는 네트워크 접속, LLM API 호출, 외부 프로세스 실행, OS 파일 삭제를 수행하지 않으며 API 키·토큰을 요구하지 않습니다.
