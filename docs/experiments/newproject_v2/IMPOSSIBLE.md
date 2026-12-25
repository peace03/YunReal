# 확인하지 못한 것·한계

- 에디터 자동 열기 실패(6회 중 2회)의 근본 원인. 실행 경로는 바꿨지만 창으로 확인하지 않았습니다(오너 지시).
- 바꾼 `NewProject.bat` GUI(폼·메시지 상자)는 창으로 확인하지 않았습니다. `-NoUi` 경로만 시험합니다.
- 디버그 시험은 프런트엔드 화면(타이틀 → 새 게임)을 돌리지 않습니다. 창이 필요합니다. `play.luau`·문자열 파일은 창 없이
  실행해 확인합니다. 화면 캡처(01~06)는 창 시험 중단 전에 만든 것입니다.
- 한글 경로 확인은 ASCII 경로에서 빌드한 실행 파일을 한글 폴더의 엔진 사본에 복사해 했습니다. 한글 경로에서의 **컴파일**은
  시험하지 않았습니다.
- 엔진의 스크립트(`run.ps1` 등) 변경은 바로 반영되지만 C++ 변경은 엔진을 다시 빌드해야 합니다.
- `.claude\skills` junction: Windows PowerShell 5.1 의 `Remove-Item -Recurse`, Git Bash `rm -rf`, `git clean -x`는 링크를
  따라갈 수 있습니다. 먼저 `cmd /c rmdir .claude\skills` 또는 `yunreal sync-project --unlink`를 실행하십시오.
- 엔진 경로에 `&`·`%` 같은 cmd 특수 문자가 있으면 `.mcp.json`의 `cmd /c` 호출은 시험하지 않았습니다.
- 자체 bat 과 `yunreal.local.json`을 쓰는 기존 프로젝트(Walking_Simulator)의 파일은 바꾸지 않았습니다. 그 `run.ps1` 호출 형태는 `-PrintCommand`로만 확인했습니다.
