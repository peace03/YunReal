# nano-code2video 아이디어 적용: 확인하지 못한 것 (2026-12-26)

- **`perf_gate` 미실행**: 렌더 경로를 바꾸지 않았습니다.
- **`render.capture_review_pack`은 시트를 직접 만들지 않음**: C++ 도구는 그대로이고, 보고서 JSON을 `scripts/contact_sheet.py`에 넘겨 만듭니다.
- **시트 리뷰가 1~2턴에 끝나는지**는 스킬 지침일 뿐 측정하지 않았습니다.
- `scripts/skills_lint.py`의 지적 3건(`curl.shape`, `dissolve.progress`, `fluid.intensity`)은 이번에 고치지 않은 스킬의 기존 항목입니다.

## 확인한 것

- Blender 5.2 headless(`-b --factory-startup --python-exit-code 1`)로 `blender_shots.py`를 두 번 실행: 두 컷 모두 픽셀 차이 0(Cycles CPU, 시드 42, 16 샘플, 960×540). 예외를 던지는 스크립트는 종료 코드 1. 일회용 `-f 1` 검사 프레임은 만든 뒤 삭제했습니다.
- `upsilon_core.json`: 손으로 쓴 상자 패치 연산 10개가 PROPS 표 5행으로 줄었습니다(파일 263줄 변경).

## 엔진 실행 확인 (2026-12-26, 릴리스 `yunreal_player`, RTX 3070 Laptop)

- CTest `contact_sheet_selftest`: 통과.
- `tools/long_qa/run.py` `upsilon_core --sheet`: 통과, 4축 모두 100점(판정 154행), 시트 4×2.
- `scripts/quality_gate.py` `upsilon_core --sheet`: 100점 통과, 시트 생성(캡처 2장이라 3열 중 한 칸은 빈칸).
- 변환 전(`f9e0f62`)과 변환 후 시나리오를 두 번씩 실행: 판정 행과 물리 궤적(310 샘플)은 네 번 모두 같습니다. 팩토리가 만든 패치 연산 10개는 변환 전과 float32 값·순서가 같습니다.
- 캡처 12장의 픽셀 차이: 전↔전 0장, 후↔후 1장, 전↔후 4~5장이며 채널 최대 차이는 모두 1/255입니다. 입력이 같으므로 렌더의 실행 간 편차로 판단했지만, 원인은 조사하지 않았습니다.
- Git Bash에서 PowerShell 빌드를 띄우면 캐시에 없는 객체에서 ccache 4.14.3이 `filesystem error: Cannot convert character sequence`로 죽었습니다. PowerShell에서 바로 실행하면 정상입니다.
