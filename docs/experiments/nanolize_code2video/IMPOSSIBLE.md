# nano-code2video 아이디어 적용: 확인하지 못한 것 (2026-12-26)

- **엔진 실행 확인 없음**: 빌드를 하지 않아 `quality_gate.py --sheet`와 `tools/long_qa/run.py --sheet`, PROPS 표로 바꾼 `upsilon_core` 시나리오를 플레이어로 돌리지 않았습니다. PROPS 팩토리가 만드는 패치 연산은 바꾸기 전 `setup` 배열과 같음(좌표 소수 4자리 비교)을 변환할 때 확인했습니다. 렌더 경로 변경이 없어 `perf_gate`는 돌리지 않았습니다.
- **`render.capture_review_pack`은 시트를 직접 만들지 않음**: C++ 도구는 그대로이고, 보고서 JSON을 `scripts/contact_sheet.py`에 넘겨 만듭니다.
- **시트 리뷰가 1~2턴에 끝나는지**는 스킬 지침일 뿐 측정하지 않았습니다.
- **CTest 경유 실행 없음**: `contact_sheet_selftest`는 스크립트를 직접 실행해 통과를 확인했습니다.
- `scripts/skills_lint.py`의 지적 3건(`curl.shape`, `dissolve.progress`, `fluid.intensity`)은 이번에 고치지 않은 스킬의 기존 항목입니다.

## 확인한 것

- Blender 5.2 headless(`-b --factory-startup --python-exit-code 1`)로 `blender_shots.py`를 두 번 실행: 두 컷 모두 픽셀 차이 0(Cycles CPU, 시드 42, 16 샘플, 960×540). 예외를 던지는 스크립트는 종료 코드 1. 일회용 `-f 1` 검사 프레임은 만든 뒤 삭제했습니다.
- `upsilon_core.json`: 손으로 쓴 상자 패치 연산 10개가 PROPS 표 5행으로 줄었습니다(파일 263줄 변경).
