# NewProject v2 — 새 프로젝트가 엔진 갱신을 따라가게 하기

기준 `00c2b70`. 캡처: `%LOCALAPPDATA%\YunReal\newproject_v2\`(오너 승인 전 삭제 금지).

## 구조

| 항목 | 내용 |
|---|---|
| 실행 로직 | `scripts/run.ps1 -Launch play\|editor\|package\|mcp` 한 곳. 프로젝트의 bat 은 `yunreal.project.json`의 `engine_root`만 읽는 ASCII 파일 |
| 패키지 | 프로젝트의 `dist\<이름>\`. 패키지 매니페스트에 `play_script`·`frontend_ui`를 써서 더블클릭해도 메뉴가 뜸 |
| 스킬·MCP | `.claude\skills` = 엔진 스킬 폴더 junction, `.mcp.json` → `scripts\yunreal_mcp.bat` |
| 재연결·이전 | `yunreal sync-project [--engine <경로>] [--project <폴더>]`, 링크만 끊기 `--unlink` |
| GUI | `NewProject.bat` → `new_project_gui.ps1`. `-NoUi`는 창 없이 같은 생성·실행 경로(시험용) |

## 원인과 수정

| 증상 | 원인 | 수정 |
|---|---|---|
| 한글 프로젝트 경로에서 플레이어 크래시 | Windows `argv`는 ANSI(CP949)인데 UTF-8 로 해석 | 앱·크래시 핸들러에 UTF-8 `activeCodePage` 매니페스트(`cmake/yr_utf8.manifest`) |
| 한글 엔진 경로에서 bat 실패 | UTF-8 로 쓴 bat 의 경로를 cmd 가 CP949 로 읽음 | bat 에서 경로를 없앰 |
| 한글 경로 패키징 때 셰이더 캐시 생략 | UTF-8 콘솔에서 `subst.exe`(OEM 출력) 목록 비교가 어긋남 | 탐침 파일로 매핑 확인 |
| `node_modules` 가 없으면 조용히 이동 안 됨 | 플레이어가 경고만 남기고 스크립트를 끔 | `run.ps1`이 `npm ci` 명령을 보여 주고 멈춤, 생성 때 경고 |
| `--headless`·`--out` 전달 실패 | `[CmdletBinding()]` 공통 매개변수와 모호 | `run.ps1`이 인자를 직접 파싱 |
| 저장소 밖 슬라이스 거부 | 플레이어에 `--project` 를 넘기지 않아 허용 루트에 프로젝트가 없음 | `quality_gate`·`brief_to_slice`가 `yunreal.project.json`이 있는 폴더만 `--project` 로 넘김. 경로 가드는 그대로 |
| 데모 문구("심해 기지") | 프런트엔드 기본 문자열이 샘플 게임 것 | 프로젝트면 프로젝트 이름을 쓰고 샘플 문구를 비움 |
| 에디터가 조용히 사라질 수 있음 | 프레임 실패에도 에디터가 exit 0 | exit 1 |

## 에디터 자동 열기

`NewProject.bat`을 UI Automation 으로 6회 실행했을 때 4회는 3~4초 안에 에디터가 앞에 떴고 2회는 뜨지 않았습니다.
프로젝트는 6회 모두 생성됐고, 실패한 2회는 남은 프로세스가 없었습니다(오류였다면 bat 의 `pause` 창이 남습니다).
**근본 원인은 확정하지 못했습니다.** 그 뒤 오너 지시로 창을 띄우는 시험을 중단했습니다.

대신 GUI 가 `Start-Process OpenEditor.bat`(셸 연결·새 콘솔)을 거치지 않고, 폼이 닫힌 뒤 `run.ps1 -PrintCommand`가
정한 명령을 `CreateProcess`로 직접 시작합니다. 8초 안에 오류로 끝나면 메시지로 알립니다. 창이 실제로 뜨는지는
이 변경 뒤 **확인하지 않았습니다**.

## 확인 결과 (2026-12-26, RTX 3070 Laptop)

| 확인 | 결과 |
|---|---|
| 디버그 전체 시험(최종 트리 `9fb1cbb` 위, 1207개) | 1~900 과 901~1207 로 나눠 실행. 실패 2건은 시간에 민감한 핫 리로드 시험(#509, #873). #873 은 단독 3회 통과. #509 는 단독 3회 중 1회 다시 실패하는 간헐 시험(앞선 두 전체 실행에서는 통과, 이 작업은 핫 리로드 소스를 바꾸지 않음). 나머지 통과, Steam Audio 등 4건은 원래 건너뜀 |
| 빌드 | debug·release `warning C` 0 |
| 한글 엔진 사본 + 한글 프로젝트, `PlayGame.bat` | 240프레임, exit 0 |
| 같은 조건의 `node_modules` 없음 | `npm ci` 명령을 보여 주고 멈춤 |
| 같은 조건의 패키징(`-SkipBuild`)·패키지 실행 | 셰이더 캐시 54개, 작업 폴더가 다른 곳인 exe 실행 exit 0, 타이틀 표시 |
| 같은 조건의 `yunreal_mcp.bat` | `initialize` 응답, stdout 은 JSON 만 |
| 프런트엔드 + TS 이동 | `bg_input`으로 `d` 1.2 s → 상자 이동(05·06 캡처) |
| 저장소 밖 `brief_to_slice` | 프로젝트 안: 1회차 100점 통과. 2회차는 다른 작업의 플레이어가 GPU 를 함께 써 예산 항목만 미달(89점). 프로젝트 밖: 거부(exit 2), 폴더 안 만듦 |
| 이전 템플릿 `sync-project` | bat·tsconfig·매니페스트·링크 갱신, 다른 MCP 서버 유지, 자체 bat 보존, `--unlink` 후 엔진 스킬 유지 |

성능 게이트는 돌리지 않았습니다. `engine/`의 렌더·런타임 소스는 바뀌지 않았고(크래시 핸들러 CMake 한 곳), 플레이어 변경은
프로젝트의 화면 문구와 매니페스트 읽기뿐입니다. 기존 장면의 픽셀 비교도 따로 하지 않았습니다.
