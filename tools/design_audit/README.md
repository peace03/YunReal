# tools/design_audit — AI 슬롭 디자인 감사 게이트

[MengTo/Skills](https://github.com/MengTo/Skills)의 `audit-ai-design-slop`(MIT, [LICENSE](LICENSE), 커밋 `e822e1e038c94172ed35ecf986c81249795bb7a8`) 절차를 옮긴 Python 표준 라이브러리 전용 도구입니다. 원본에는 실행 코드가 없으며 이 검사기는 YunReal에서 새로 썼습니다. 감사 절차는 `ui-layout-spec` 스킬의 `references/design-slop-audit.md`에 있습니다.

```powershell
python -P tools/design_audit/slop_gate.py tools/design_audit/examples/pass.json   # 종료 코드 0
python -P tools/design_audit/slop_gate.py tools/design_audit/examples/fail.json   # 종료 코드 1
python -P -m unittest discover -s tools/design_audit/tests -p "test_*.py" -v
```

## 보고 형식

- `scope`: 실제로 본 화면·상태·뷰포트(1개 이상).
- `findings[]`: `priority`(P0~P3), `class`(`defect`·`slop`), `status`(`open`·`fixed`·`accepted`, 기본 `open`), `pattern`, `evidence`, `harm`, `fix`.
- `unknowns[]`: 확인하지 못한 상태(선택).

종료 코드: 0 = 통과, 1 = 열린 P0·P1 있음, 2 = 읽기 실패 또는 형식 오류(증거 누락, 숫자 점수, P0·P1을 `accepted`로 표시). 화면을 보고 판정하는 도구가 아닙니다.
