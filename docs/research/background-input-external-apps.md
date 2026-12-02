# 협조하지 않는 외부 앱의 백그라운드 제어 조사와 프로토타입

- 작성: 2026-12-02, 환경: Windows 10 Pro 19045, Windows PowerShell 5.1, Edge(설치본), Orca computer-use 1.0.0
- 목표: YunReal 에이전트가 **사용자의 실제 마우스·키보드·포커스를 가져가지 않고**(`SendInput`, 좌표 클릭, 창 복원 금지) 앱의 협조 없이 임의 Windows 앱을 어디까지 조작할 수 있는가.
- 산출물: `scripts/bg_external.ps1`(프로토타입), 이 문서. 엔진의 `--bg-input` 경로(`docs/architecture/05-ai-bridge-and-mcp.md` §6)는 **앱이 협조하는** 경우이고, 이 문서는 **협조하지 않는** 앱을 다룬다.

표기: **[실측]** = 이 PC에서 직접 실행해 확인. **[문서]** = 1차 자료(공식 문서·소스)로 확인했으나 이 PC에서는 실행 안 함. **[미검증]** = 확인하지 못함.

## 1. 결론 요약

| 대상 | 1순위 | 보조 | 비고 |
|---|---|---|---|
| Chrome / Edge / Electron / WebView2 | **CDP** (`--remote-debugging-port`) | UIA(접근성 트리, 제한적) | OS 입력과 완전히 무관. 한글·스크린샷·스크롤 전부 [실측] 성공 |
| 네이티브 Win32/WinForms/WPF/UWP | **UIA 패턴**(Invoke/Value/Toggle/SelectionItem/Scroll) | Win32 `PostMessage`(BM_CLICK, WM_CHAR, WM_VSCROLL) | 둘 다 [실측] 성공. 앱이 패턴을 노출하지 않으면 PostMessage |
| 게임·자체 렌더 UI(ImGui/SDL, Unity, Unreal 등) | **앱 협조**(우리 엔진처럼 전용 메시지·플래그) | — | UIA·PostMessage는 입력 상태를 직접 읽는 앱에 통하지 않음 [문서] |
| 임의 앱을 "진짜" 키보드·마우스로 조작해야 함 | 별도 세션·VM(RDP 루프백, Hyper-V, Windows Sandbox) | 숨은 데스크톱 | **[미검증]** — 이 문서에서는 구현하지 않음 |

핵심 사실 두 가지:
1. 포커스·마우스를 뺏지 않는 경로는 **(a) 앱의 접근성/자동화 API(UIA), (b) 앱 창에 직접 메시지(PostMessage), (c) 앱이 열어 준 프로토콜(CDP)** 셋뿐이다. 모두 "앱이 그 입력을 받아들이는 구조여야" 동작한다.
2. `SendInput`은 사용자 입력과 같은 큐를 쓰므로(§3.4) 격리가 불가능하다. 격리하려면 입력 데스크톱/세션 자체를 분리해야 한다.

## 2. 프로토타입: `scripts/bg_external.ps1`

PowerShell 5.1, 외부 의존성 없음, UTF-8 BOM, 한국어 도움말. `SendInput`·`SetCursorPos`·`SetForegroundWindow`·`AttachThreadInput`을 **전혀 호출하지 않는다**.

### 2.1 안전 장치
- UIA/Win32 경로는 `-Process`(프로세스 이름)와 `-Title`(창 제목 부분 일치)을 **둘 다** 요구하고, **정확히 한 개** 창이 일치할 때만 동작한다. 0개/2개 이상이면 후보를 출력하고 실패한다.
- CDP 경로는 `127.0.0.1`의 `-Port`와 `-Title`(탭 제목 또는 URL 부분 일치)을 요구하고, 정확히 한 개 페이지가 일치해야 한다.
- `-Guard`: 동작 전후 `GetCursorPos`·`GetForegroundWindow`를 읽어 출력하고 달라지면 종료 코드 3.

### 2.2 명령

| 경로 | `-Action` | 설명 |
|---|---|---|
| UIA | `list` | 컨트롤 트리 덤프(이름·AutomationId·클래스·지원 패턴). `-Depth` |
| UIA | `invoke` `set-value` `get-value` `toggle` `select` `scroll` `expand` | 요소는 `-Name`(와일드카드) `-AutomationId` `-ControlType` `-Index`로 지정 |
| Win32 | `click-control` | `Button`이면 `BM_CLICK`, 아니면 `WM_MOUSEMOVE`+`WM_LBUTTONDOWN/UP`(클라이언트 좌표 `-X -Y`, 기본 중앙). 대상은 `-ClassName` `-Text` `-Index` |
| Win32 | `send-text` | `WM_CHAR`(UTF-16 코드 유닛 단위, 한글·이모지 가능) 또는 `-Mode settext`(`WM_SETTEXT`) |
| Win32 | `get-text` `win-scroll` `win-screenshot` | `WM_GETTEXT`, `WM_VSCROLL`, `PrintWindow(PW_RENDERFULLCONTENT)` |
| CDP | `cdp-list` `cdp-click` `cdp-type` `cdp-key` `cdp-scroll` `cdp-eval` `cdp-screenshot` | `ClientWebSocket` 직접 구현. `-Selector`(CSS) 또는 `-X -Y`, 한글은 `Input.insertText` |

예:
```powershell
# 계산기(UWP): 창은 ApplicationFrameHost 가 호스팅
bg_external.ps1 -Action invoke -Process ApplicationFrameHost -Title 계산기 -AutomationId num7Button -Guard
# 메모장: UIA Value 패턴 / Win32 WM_CHAR
bg_external.ps1 -Action set-value -Process notepad -Title "제목 없음" -ControlType Edit -Value "안녕"
bg_external.ps1 -Action send-text -Process notepad -Title "제목 없음" -ClassName Edit -Text "가나다"
# Edge: msedge --remote-debugging-port=9333 --user-data-dir=<임시 폴더> 로 띄운 뒤
bg_external.ps1 -Action cdp-click -Port 9333 -Title "내 페이지" -Selector "#btn" -Guard
```

### 2.3 구현 중 발견한 함정 (실측)
- **.NET `System.Windows.Automation`은 부적합.** PowerShell 5.1의 관리형 UIA 래퍼는 메모장 Edit·WinForms Button을 전부 **패턴 0개인 빈 `Pane`**으로 보여줬다(WinForms 클래스명이 `WindowsForms10.BUTTON.app...`처럼 변형되어 관리형 프록시가 매칭 못 함). 같은 창을 Orca(네이티브 UIA)는 Button/CheckBox(Toggle)/ListItem(Select)/Scroll로 정확히 본다. 그래서 네이티브 `UIAutomationCore.dll` 타입 라이브러리에서 .NET Framework 내장 `TypeLibConverter`로 interop 어셈블리를 한 번 생성(`%LOCALAPPDATA%\YunReal\bg_external\Interop.UIA.dll`, 이후 재사용)하고 얇은 C# 래퍼로 호출한다. 외부 패키지 불필요.
- COM 요소를 PowerShell로 되돌리면 인터페이스 형이 사라져(`__ComObject`) 재호출이 안 된다 → 요소 탐색과 동작을 C# 안에서 끝낸다.
- `PostMessage`를 `CharSet` 기본값으로 P/Invoke하면 ANSI 변형(`PostMessageA`)이 선택되어 `WM_CHAR` 한글이 깨질 수 있어 `PostMessageW`를 명시했다.

## 3. 조사 결과

### 3.1 Win32 메시지 (`PostMessage`/`SendMessage`)
- **되는 것** [실측]: 표준 컨트롤에 `BM_CLICK`, `WM_LBUTTONDOWN/UP`, `WM_CHAR`, `WM_SETTEXT`, `WM_VSCROLL`. 메모장 Edit에 한글+이모지 `WM_CHAR`, WinForms 버튼 클릭, WinForms ListBox/Panel 스크롤 모두 성공(§4).
- **한계** [문서]:
  - 포스트한 키 메시지는 **키 상태를 갱신하지 않는다.** `GetKeyState`/`GetAsyncKeyState`는 실제 키 상태를 반환하므로 이를 읽는 앱은 눌림을 못 본다. Raymond Chen: "simulating keyboard input by posting keyboard input messages is not reliable for many reasons" — <https://devblogs.microsoft.com/oldnewthing/20050530-11/?p=35513>
  - 포스트된 메시지는 입력 큐가 아니라 posted-message 큐로 가므로 `WH_KEYBOARD` 훅도 호출되지 않는다 — <https://devblogs.microsoft.com/oldnewthing/20150925-00/?p=91511>, <https://devblogs.microsoft.com/oldnewthing/20250319-00/?p=110979>
  - AutoHotkey `ControlSend`: 수정키 이벤트가 활성 창에 영향을 줄 수 있고 메뉴 바는 조작 못 함. Edit 류는 `ControlSetText`/`SendMessage`가 더 안정적 — <https://www.autohotkey.com/docs/v1/lib/ControlSend.htm>, <https://www.autohotkey.com/docs/v2/lib/ControlSend.htm>
  - 포커스를 요구하는 앱(입력을 `GetFocus`/`WM_ACTIVATE` 상태에 의존), Raw Input·DirectInput을 쓰는 게임, SDL/ImGui처럼 전역 커서를 매 프레임 읽는 앱은 무시한다. 우리 엔진 에디터가 정확히 이 경우이며 §6의 전용 메시지가 필요했던 이유다(저장소 문서, [실측]).
  - `WM_ACTIVATE`/포커스 위장은 **하지 않았다.** 위장하면 앱 내부 포커스 상태만 바뀌지 OS 포그라운드는 안 바뀌지만, 앱이 오작동할 위험이 크고 이번 목표(정상 앱 지원)에 필요하지 않았다.
- **Chromium/Electron이 PostMessage를 받는가**: **[미검증]**. 이 프로토타입은 Chromium에 CDP를 쓰므로 시험하지 않았다. 렌더 위젯(`Chrome_RenderWidgetHostHWND`)은 자체 입력 처리를 하므로 신뢰하지 않는 것이 안전하다.
- 도구: AutoHotkey(`ControlClick`, `ControlSend`, `PostMessage`), pywinauto `win32` backend도 같은 메커니즘이라 같은 한계를 가진다 [문서, 위 AutoHotkey 링크].

### 3.2 UI Automation(UIA)
- 패턴은 컨트롤의 기능 단위 인터페이스이며(`InvokePattern`, `ValuePattern`, `TogglePattern`, `SelectionItemPattern`, `ScrollPattern`, `ExpandCollapsePattern`, `WindowPattern`), 컨트롤이 **동적으로** 지원 여부를 바꿀 수 있다 — <https://learn.microsoft.com/en-us/windows/win32/WinAuto/uiauto-controlpatternsoverview>, 컨트롤별 매핑 <https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-controlpatternmapping>
- 패턴 호출은 **프로바이더(앱)가 직접 수행**하므로 마우스·포커스·창 활성화가 필요 없다 [실측]: 계산기 `Invoke` 4회로 `7+8=15`, `9×9=81`; WinForms `Invoke`/`Toggle`/`SelectionItem.Select`/`Scroll`/`Value.SetValue`; 메모장 `Value.SetValue`(한글·개행). 전 구간 `GetCursorPos`·`GetForegroundWindow` 불변(§4).
- **포커스가 필요한 것**: `SetFocus`는 정의상 포커스를 옮긴다(사용하지 않음). 일부 프로바이더는 `Invoke`/`SetValue` 내부에서 포커스를 가져가거나 모달 대화상자를 띄우며 `Invoke`가 반환하지 않을 수 있다(이번 시험 대상에서는 발생하지 않음, 일반론 [문서]). 키 입력(`SendKeys` 계열)은 UIA에 없어서 텍스트는 `ValuePattern`만 가능하다.
- **한계 [실측]**: 앱이 패턴을 노출해야 한다. 메모장에서 `Scroll`은 내용이 넘치지 않으면 "Operation is not valid"로 실패(정상). 자체 렌더 UI(ImGui, 게임)는 UIA 트리가 사실상 비어 있다. 드래그, 임의 좌표 클릭, 휠 입력은 UIA에 대응 패턴이 없다.
- **.NET 래퍼 vs 네이티브**: §2.3 참조.
- **Orca `orca computer`**: 같은 UIA 기반(`providerVersion 1.0.0`)이며 `get-app-state`로 요소 인덱스를 받아 `click --element-index`로 패턴 호출을 한다. 좌표 클릭은 실제 마우스가 필요하다는 이유로 백그라운드에서 거절된다(스킬 문서). 같은 이유로 이 프로토타입도 좌표 마우스 대신 UIA/메시지만 쓴다.
- 기존 도구 현황:
  - **WinAppDriver**(Appium for Windows): Microsoft가 수년째 유지하지 않음. 저장소 자체는 아카이브되지 않았으나 릴리스·도구만 호스팅 — <https://github.com/microsoft/WinAppDriver>, <https://learn.microsoft.com/en-us/answers/questions/1455246/is-the-tool-winappdriver-dead-or-not>, Appium 측 경고 <https://github.com/appium/appium-windows-driver>, <https://webdriver.io/docs/desktop-testing/windows>. 대안으로 FlaUI.WebDriver <https://github.com/FlaUI/FlaUI.WebDriver>.
  - **FlaUI**, **pywinauto `uia` backend**: 네이티브 UIA 래퍼. 이 프로토타입과 같은 패턴 호출을 쓴다. [문서, 미설치로 실행 안 함]
  - Sikuli / 좌표·이미지 기반 도구, Interception 드라이버(커널 입력 주입): 둘 다 실제 입력 장치 경로이므로 이번 원칙에 위배된다.

### 3.3 Chromium / Electron / WebView2 — CDP
- CDP는 브라우저 프로세스 내부에서 렌더러에 직접 이벤트를 주입하므로 OS 입력과 무관하고 창이 가려져 있거나 비활성이어도 동작한다. `Input.dispatchMouseEvent`(mousePressed/Released/Moved/mouseWheel), `Input.dispatchKeyEvent`, `Input.insertText`(IME식 텍스트 삽입), `Runtime.evaluate`, `Page.captureScreenshot` — 공식 레퍼런스 <https://chromedevtools.github.io/devtools-protocol/tot/Input/>, PDL 원본 <https://chromium.googlesource.com/devtools/devtools-frontend/+/main/node_modules/devtools-protocol/pdl/domains/Input.pdl>. Puppeteer/Playwright도 동일 방식이다(Puppeteer `Input.ts` 소스: <https://chromium.googlesource.com/devtools/devtools-frontend/+/bcb3bc8d41631b14db34728f72e2857b81ae40fa/node_modules/puppeteer-core/src/common/Input.ts>).
- [실측] Edge(임시 프로필, 포트 9333): `cdp-click` 2회 → `clicks=2`, 한글+이모지 `Input.insertText`, `Enter`/`Backspace` 키 이벤트, `mouseWheel`로 `scrollY=600`, `Page.captureScreenshot` PNG 저장 모두 성공. 커서 1040,996·포그라운드 불변.
- **디버그 포트 여는 방법과 보안**:
  - Chrome/Edge: `--remote-debugging-port=<포트>`. **Chrome 136부터 기본 데이터 디렉터리에서는 이 스위치가 무시**되므로 별도 `--user-data-dir`(임시 프로필)가 필요하다 — <https://developer.chrome.com/blog/remote-debugging-port>. (Edge는 우리 PC에서 임시 프로필로 동작 확인. Chrome 136+ 동작은 문서 근거, 이 PC에서 Chrome은 시험하지 않음.)
  - Electron: `--remote-debugging-port=<포트>` 명령줄 스위치, 또는 메인 스크립트에서 `app.commandLine.appendSwitch('remote-debugging-port', ...)`(ready 이전). `--inspect`는 메인 프로세스 Node 인스펙터(기본 127.0.0.1:9229) — <https://www.electronjs.org/docs/latest/api/command-line-switches>. Electron 앱이 이 스위치를 막아 두었거나(Fuses) 패키징으로 못 넘기면 못 연다 [일반론, 미검증].
  - 보안: 디버그 포트는 해당 프로필의 쿠키·세션을 통째로 읽고 임의 JS를 실행할 수 있는 **전권**이다. 항상 `127.0.0.1`에만 바인딩, 임시 프로필 사용, 사용자의 평소 프로필에는 절대 열지 않는다(Chrome 136 변경의 이유가 바로 이것 — 위 링크).
  - 한계: 네이티브 창 크롬(제목 표시줄, 파일 대화상자, 인쇄 대화상자)은 CDP 밖. 파일 선택창 등은 UIA로 처리.

### 3.4 격리된 입력 공간 (숨은 데스크톱 / 세션 / VM) — **구현·실측 안 함**
- 데스크톱은 윈도우 스테이션 안의 별도 객체이고, **입력 데스크톱(활성 데스크톱)만 사용자 입력을 받는다.** 창 메시지는 같은 데스크톱의 프로세스끼리만 보낼 수 있다 — <https://learn.microsoft.com/windows/win32/winstation/desktops>, <https://learn.microsoft.com/en-us/windows/win32/winstation/window-station-and-desktop-functions>, `SetThreadDesktop`은 스레드에 창/훅이 있으면 실패 <https://learn.microsoft.com/windows/win32/api/winuser/nf-winuser-setthreaddesktop>
- 따라서 `CreateDesktop`으로 만든 숨은 데스크톱에 앱을 `STARTUPINFO.lpDesktop`으로 띄우면 사용자의 화면·입력과 **분리**된다는 것은 문서로 뒷받침된다. 이는 악성코드 hVNC가 쓰는 기법이기도 하다 — Microsoft Defender 블로그 <https://techcommunity.microsoft.com/blog/microsoftthreatprotectionblog/detect-suspicious-processes-running-on-hidden-desktops/4072322>, 사례 <https://www.securityweek.com/medusahvnc-malware-uses-hidden-windows-desktops-to-evade-detection/>. 이 때문에 EDR이 경보를 낼 가능성이 높고, 우리 도구에 도입하는 것은 정책상 부담이다.
- **[미검증]**: 숨은 데스크톱 안에서 `SendInput`이 실제로 그 데스크톱 앱에 전달되는지(입력 큐 라우팅은 입력 데스크톱 기준이라 전달되지 않을 가능성이 높다고 판단하나 확인 못 함), UIA가 다른 데스크톱의 창을 열거할 수 있는지, 가상 데스크톱(Win10/11 Virtual Desktops)에서 `SendInput`의 대상(활성 가상 데스크톱 기준일 것으로 추정), RDP 루프백·Windows Sandbox·Hyper-V의 설정 비용. 조사 중 신뢰할 만한 1차 자료를 찾지 못했다.
- 권장: 숨은 데스크톱은 보류. 정말로 실제 입력이 필요한 앱은 **VM/별도 세션**에서 돌리고 그 안에서 에이전트를 실행하는 편이 정책·안정성 면에서 낫다(구현 비용이 크므로 필요가 생길 때 별도 작업으로).

## 4. 실측 로그 (이 PC, 모든 대상은 직접 띄운 것)

각 호출에 `-Guard`를 붙여 호출 전후 값을 비교했다. 사용자가 사용 중인 PC라서 **사용자의 실제 마우스가 움직인 호출이 몇 번 있었고**(예: `커서 1597,507 -> 1595,507`), 그때만 "변경됨"으로 표시됐다. 같은 동작을 반복하면 곧바로 불변으로 돌아오며(아래 토글 6회 중 5회 불변), 도구가 마우스·포그라운드를 건드리지 않음은 호출 코드 구조(SendInput 계열 미사용)와 불변 판정이 대부분인 점으로 확인했다. 포그라운드가 달라진 판정이 한 번 있었는데(WinForms `toggle`) 직후 모든 호출에서 같은 값으로 돌아왔고 `toggle` 6회 재시험은 전부 불변이어서 다른 활동(사용자·다른 워커)이 일으킨 일시적 변화로 판단한다.

| 대상 | 동작 | 결과 | 커서/포그라운드 |
|---|---|---|---|
| 메모장(classic) | UIA `set-value`(한글+개행) → `get-value` | `UIA 한글 세트값\n둘째 줄` 반환 | 불변 |
| 〃 | `WM_CHAR` `가나다 hello 😀` → `WM_GETTEXT` | 그대로 반환(이모지 포함) | 불변(1회는 사용자 마우스 이동) |
| 〃 | `WM_SETTEXT`, `WM_VSCROLL`, `WM_LBUTTON*`, `PrintWindow` 836×759 | 성공 | 불변 |
| 〃 | UIA `scroll`(내용이 안 넘침) | 실패: `Operation is not valid due to the current state of the object` | — |
| 계산기(UWP, `ApplicationFrameHost`) | UIA `invoke` 7,+,8,= → `표시는 15`; 9,×,9,= → `표시는 81` | 성공(`CalculatorResults` Text 이름으로 확인) | 불변 |
| 〃 | `PrintWindow(PW_RENDERFULLCONTENT)` 336×541 | UWP도 정상 캡처 | 불변 |
| WinForms(PowerShell 제작, 한글 입력 포함) | UIA `invoke` Button, `toggle` CheckBox, `set-value` Edit, `select` ListItem, `scroll` List(세로 13.5%)·Panel(20%) | 성공 | 불변 |
| 〃 | Win32 `click-control`(Button 중앙 `WM_LBUTTON*`) → `clicks=2`, `WM_CHAR` 이어쓰기, `win-scroll`, `PrintWindow` 420×480 | 성공 | 불변 |
| Edge(임시 프로필, 포트 9333) | `cdp-click`×2 → `clicks=2`, `cdp-type` `한글 입력 ABC 😀`, `cdp-key` Enter/Backspace, `cdp-scroll` → `scrollY=600`, `cdp-screenshot` | 전부 성공(Backspace가 이모지 한 글자를 지움) | 불변 |
| 오입력 방지 | `-Title` 불일치/미지정, 존재하지 않는 요소, 없는 탭 | 명확한 한국어 오류, 종료 코드 2 | — |

미시험: Chrome(PC에 있으나 Edge로 대체), Chromium 렌더 위젯에 PostMessage, 숨은 데스크톱, WPF 샘플(WinForms가 같은 UIA 경로를 검증), Electron 앱.

## 5. 대상 유형별 의사결정 표

신뢰도: ◎ 실측 성공, ○ 문서상 가능·미시험, △ 조건부, ✕ 불가. 포커스는 모두 "불필요"가 전제인 경로만 표에 넣었다.

| 대상 \ 동작 | 클릭 | 드래그 | 스크롤 | 키 | 텍스트·한글 | 스크린샷 | 구현 난이도 |
|---|---|---|---|---|---|---|---|
| Chromium/Electron/WebView2 (CDP) | ◎ | ○ (`mousePressed→Moved→Released`) | ◎ | ◎ | ◎ (`insertText`) | ◎ | 낮음 (포트·프로필 필요) |
| 네이티브 Win32 표준 컨트롤 (UIA) | ◎ Invoke/Toggle/Select | ✕ | ◎ Scroll 패턴 | ✕ | ◎ Value만 | △ (`PrintWindow`) | 낮음 |
| 네이티브 Win32 표준 컨트롤 (PostMessage) | ◎ BM_CLICK / WM_LBUTTON* | △ (이동 메시지 시퀀스, 앱 의존) | ◎ WM_VSCROLL | △ WM_KEYDOWN은 GetKeyState 불일치 | ◎ WM_CHAR/WM_SETTEXT | ◎ PrintWindow | 낮음 |
| WinForms | ◎ | ✕ | ◎ | △ | ◎ | ◎ | 낮음 |
| WPF / UWP / WinUI | ◎ (UIA, 계산기 실측) | ✕ | ○ | ✕ | ○ Value 패턴 노출 시 | ◎ (UWP 실측) | 낮음 (자체 렌더라 PostMessage 불가, UIA 의존) |
| Qt / GTK / Java Swing | △ (접근성 브리지 활성화 필요) | ✕ | △ | ✕ | △ | ◎ PrintWindow | 중간 [미시험] |
| 게임 엔진 에디터·게임 (SDL/ImGui, Unity, Unreal, DirectInput) | ✕ UIA 트리 빈약 | ✕ | ✕ | ✕ GetAsyncKeyState/RawInput | ✕ | △ 캡처만 | **앱 협조 필요** (전용 메시지·플래그, 저장소 §6) |
| UAC/보안 데스크톱, 높은 무결성 프로세스 | ✕ (UIPI가 낮은 무결성 메시지 차단) [문서 일반론] | | | | | | 불가 |

## 6. 권장 구성

1. **Chromium 계열은 항상 CDP.** 에이전트가 앱을 직접 실행할 수 있으면 `--remote-debugging-port` + 임시 `--user-data-dir`로 띄운다. 사용자가 이미 쓰는 브라우저 탭에는 절대 연결하지 않는다.
2. **네이티브는 UIA 우선, PostMessage 보조.** `bg_external.ps1 -Action list`로 먼저 패턴 지원을 확인한다. Invoke/Value/Toggle/SelectionItem/Scroll이 있으면 UIA를, 없는 표준 컨트롤(메모장 Edit의 `WM_CHAR` 등)이면 PostMessage를 쓴다. 키 시퀀스·드래그·휠이 필요하면 앱 협조 없이는 하지 않는다.
3. **게임/자체 렌더 앱은 앱 협조.** 우리 엔진처럼 전용 메시지(`WM_APP+0x11/0x12`)를 받는 구조를 도입하거나, 그 앱에 CDP/UIA 브리지를 달 수 없으면 "자동 조작 불가"로 에이전트에게 알린다.
4. **실제 입력이 꼭 필요하면 격리 환경**(VM/별도 세션)에서 에이전트가 사용자와 다른 입력 장치 위에서 돌게 한다. 숨은 데스크톱은 EDR 경보 가능성이 높아 기본 권장하지 않는다.
5. **오입력 방지는 도구 기본값으로 강제**한다: 프로세스+창 제목 필수, 단일 일치, CDP는 localhost+탭 제목 필수.

## 7. 알려진 한계 (프로토타입)

- UIA 열거는 `FindAll(Descendants)` 후 이름 필터라서 항목이 수천 개인 트리(큰 리스트)에서는 느릴 수 있다.
- 첫 UIA 사용 시 interop DLL 생성에 수 초 걸린다(이후 캐시). `TypeLibConverter`는 .NET Framework 전용이라 PowerShell 7(.NET Core)에서는 동작하지 않는다.
- `Invoke`가 모달 대화상자를 띄우는 요소는 호출이 반환하지 않을 수 있다(시간 제한 없음).
- `win-screenshot`(`PrintWindow`)은 GPU 가속 자체 렌더 창(Vulkan 등)에서 빈 화면일 수 있다(미시험). Chromium은 `cdp-screenshot`을 쓴다.
- CDP `cdp-type`은 `Input.insertText`라 `keydown` 이벤트를 만들지 않는다. 이벤트가 필요한 폼에는 `cdp-key`를 병행한다.
- 드래그·수정키·IME 조합은 이 프로토타입 범위 밖이다.
