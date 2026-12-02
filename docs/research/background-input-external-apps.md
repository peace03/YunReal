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
| 위가 모두 안 되고 "진짜" 입력만 받는 앱 | **별도 입력 환경(VM·원격/별도 세션)** | — | **숨은 데스크톱은 불가**(§3.4 실측: SendInput이 ERROR_ACCESS_DENIED). 격리 입력 공간의 유일한 후보였으나 실패 |

핵심 사실 두 가지:
1. 포커스·마우스를 뺏지 않는 경로는 **(a) 앱의 접근성/자동화 API(UIA), (b) 앱 창에 직접 메시지(PostMessage), (c) 앱이 열어 준 프로토콜(CDP)** 셋뿐이다. 모두 "앱이 그 입력을 받아들이는 구조여야" 동작한다.
2. `SendInput`은 입력 데스크톱(사용자 화면)에만 들어간다. 숨은 데스크톱에서는 호출 자체가 거부되므로(§3.4 실측) **같은 OS 세션 안에서 격리된 "진짜 입력"은 만들 수 없다.** 가능한 것은 숨은 데스크톱에서 UIA·창 메시지를 쓰는 것뿐이다.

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
| 숨은 데스크톱 | `desktop-launch` `desktop-exec` `desktop-list` `desktop-screenshot` | `CreateDesktop`("Yr" 접두사 이름만 허용)에 앱 실행 / 그 안에서 이 스크립트를 실행(UIA·창 메시지) / 창 목록 / `PrintWindow` 캡처. **입력 주입(SendInput)은 없음** |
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
- **Chromium이 PostMessage를 받는가 [실측, Edge 임시 프로필]**: **받는다.** Edge 최상위 창의 자식 `Chrome_RenderWidgetHostHWND`에 `WM_LBUTTONDOWN/UP`을 보내 페이지 버튼이 눌렸고(`clicks=1`), 같은 HWND에 `WM_CHAR`를 보내 직전에 클릭해 둔 `<input>`에 `abc`가 입력됐다(`document.activeElement=inp`). 포그라운드는 사용자 창 그대로. 주의점: (1) 렌더 위젯 HWND는 창이 뜬 직후 한동안 없을 수 있다(첫 시도는 "자식 컨트롤 없음"으로 실패, 8초 뒤에는 존재). (2) 클릭으로 페이지 포커스를 먼저 줘야 `WM_CHAR`가 먹는다(포커스 없이 보낸 첫 시도는 입력 `""`). (3) 한글 `WM_CHAR`는 **시험하지 않음**. (4) 좌표는 CSS px × DPR(DPR=1에서만 확인). 그래도 Chromium에는 CDP가 훨씬 안정적이므로 CDP를 못 여는 Chromium 앱의 차선책으로만 본다.
- 도구: AutoHotkey(`ControlClick`, `ControlSend`, `PostMessage`), pywinauto `win32` backend도 같은 메커니즘이라 같은 한계를 가진다 [문서, 위 AutoHotkey 링크].

### 3.2 UI Automation(UIA)
- 패턴은 컨트롤의 기능 단위 인터페이스이며(`InvokePattern`, `ValuePattern`, `TogglePattern`, `SelectionItemPattern`, `ScrollPattern`, `ExpandCollapsePattern`, `WindowPattern`), 컨트롤이 **동적으로** 지원 여부를 바꿀 수 있다 — <https://learn.microsoft.com/en-us/windows/win32/WinAuto/uiauto-controlpatternsoverview>, 컨트롤별 매핑 <https://learn.microsoft.com/en-us/windows/win32/winauto/uiauto-controlpatternmapping>
- 패턴 호출은 **프로바이더(앱)가 직접 수행**하므로 마우스·포커스·창 활성화가 필요 없다 [실측]: 계산기 `Invoke` 4회로 `7+8=15`, `9×9=81`; WinForms `Invoke`/`Toggle`/`SelectionItem.Select`/`Scroll`/`Value.SetValue`; 메모장 `Value.SetValue`(한글·개행). 전 구간 `GetCursorPos`·`GetForegroundWindow` 불변(§4).
- **포커스가 필요한 것**: `SetFocus`는 정의상 포커스를 옮긴다(사용하지 않음). 일부 프로바이더는 `Invoke`/`SetValue` 내부에서 포커스를 가져가거나 모달 대화상자를 띄우며 `Invoke`가 반환하지 않을 수 있다(이번 시험 대상에서는 발생하지 않음, 일반론 [문서]). 키 입력(`SendKeys` 계열)은 UIA에 없어서 텍스트는 `ValuePattern`만 가능하다.
- **WPF [실측]**: PowerShell로 만든 WPF 창(`ShowActivated=false`)에서 `Invoke`(6회 → `clicks=6`), `Toggle`, `Value.SetValue`(한글), `SelectionItem`, `Scroll`(List 세로 8.9%) 모두 성공. WPF 컨트롤은 AutomationId가 `Name`으로 노출되고 패턴이 정확하다.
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
- [실측] **Electron**: 로컬에 있는 GitHub Desktop 3.7.0(Electron)을 **별도 `--user-data-dir`(임시) + `--remote-debugging-port=9336`**으로 새로 띄워(기존 사용자 인스턴스·Discord는 건드리지 않음) `/json`에서 페이지 목록을 얻고, `cdp-eval`로 DOM(`Sign in to GitHub.com` 버튼 텍스트)을 읽고 `cdp-screenshot`(80,170 bytes)까지 성공. 커서·포그라운드 불변. VS Code는 이 PC에 없어 시험하지 못했다.
- **디버그 포트 여는 방법과 보안**:
  - Chrome/Edge: `--remote-debugging-port=<포트>`. **Chrome 136부터 기본 데이터 디렉터리에서는 이 스위치가 무시**되므로 별도 `--user-data-dir`(임시 프로필)가 필요하다 — <https://developer.chrome.com/blog/remote-debugging-port>. (Edge는 우리 PC에서 임시 프로필로 동작 확인. Chrome 136+ 동작은 문서 근거, 이 PC에서 Chrome은 시험하지 않음.)
  - Electron: `--remote-debugging-port=<포트>` 명령줄 스위치, 또는 메인 스크립트에서 `app.commandLine.appendSwitch('remote-debugging-port', ...)`(ready 이전). `--inspect`는 메인 프로세스 Node 인스펙터(기본 127.0.0.1:9229) — <https://www.electronjs.org/docs/latest/api/command-line-switches>. Electron 앱이 이 스위치를 막아 두었거나(Fuses) 패키징으로 못 넘기면 못 연다 [일반론, 미검증].
  - 보안: 디버그 포트는 해당 프로필의 쿠키·세션을 통째로 읽고 임의 JS를 실행할 수 있는 **전권**이다. 항상 `127.0.0.1`에만 바인딩, 임시 프로필 사용, 사용자의 평소 프로필에는 절대 열지 않는다(Chrome 136 변경의 이유가 바로 이것 — 위 링크).
  - 한계: 네이티브 창 크롬(제목 표시줄, 파일 대화상자, 인쇄 대화상자)은 CDP 밖. 파일 선택창 등은 UIA로 처리.

### 3.4 격리된 입력 공간 — 숨은 데스크톱 방식 결론: **SendInput 불가** (실측)

**실험 전 문서 확인** (입력이 사용자 화면으로 새지 않는지 먼저 확인):
- 입력 데스크톱(활성 데스크톱)만 사용자 입력을 받고, 창 메시지는 같은 데스크톱 프로세스끼리만 보낼 수 있다 — <https://learn.microsoft.com/windows/win32/winstation/desktops>, <https://learn.microsoft.com/en-us/windows/win32/winstation/window-station-and-desktop-functions>. `SetThreadDesktop`은 스레드에 창/훅이 있으면 실패 — <https://learn.microsoft.com/windows/win32/api/winuser/nf-winuser-setthreaddesktop>
- Microsoft 기술 블로그: 호출 스레드가 활성 데스크톱이 아니고 그 데스크톱의 `DESKTOP_JOURNALPLAYBACK` 권한이 없으면 SendInput이 **오류 없이 무시**된다 — <https://learn.microsoft.com/en-us/archive/blogs/alejacma/sendinput-doesnt-work-but-it-doesnt-return-an-error>. Wine 테스트도 "스레드 데스크톱이 입력 데스크톱일 때만 SendInput 성공, 입력 데스크톱이 바뀌면 실패"를 기대한다(<https://list.winehq.org/archives/list/wine-gitlab@list.winehq.org/message/JF4KG5HZYAEVWCGDM3QZ37DWBR5FYKQ7> 등). SendInput 공식 문서는 UIPI로 막힌 경우 0을 반환한다고 한다 — <https://learn.microsoft.com/windows/win32/api/winuser/nf-winuser-sendinput>.
- 따라서 "숨은 데스크톱 입력은 사용자 데스크톱으로 샐 수 있다"는 위험을 가정하고, **사용자 데스크톱에 카나리 프로세스**(저수준 키보드·마우스 훅 `WH_KEYBOARD_LL`/`WH_MOUSE_LL`, **`injected` 플래그가 켜진 이벤트만** 기록하고 실제 사용자 입력은 기록하지 않음)를 두고, 시험 입력은 무해한 `F24`(VK 0x87)와 상대 이동 0으로 한정했다. 클릭은 위 시험이 실패했으므로 보내지 않았다.

**실험 [실측]**: `CreateDesktop("YrHidden", GENERIC_ALL)`(DESKTOP_JOURNALPLAYBACK 포함, 가장 유리한 권한) → `CreateProcess`(`lpDesktop="WinSta0\YrHidden"`)로 WinForms 창 실행 → 새 스레드에서 `SetThreadDesktop` 후 `SendInput`.
- 창 생성·실행: 성공. 입력 데스크톱은 계속 `Default`, 사용자 포그라운드 불변. 숨은 창은 `EnumDesktopWindows`로 열거되고 창의 `Shown` 이벤트도 기록됨.
- 스레드 데스크톱: `thread desktop=YrHidden`(SetThreadDesktop 성공).
- `SendInput(F24 down/up)`: **반환 0/2, `GetLastError()=5`(ERROR_ACCESS_DENIED)**. `SendInput(MOUSEEVENTF_MOVE 0,0)`: **반환 0/1, lastError=5**.
- 숨은 앱의 입력 로그: 이벤트 없음. **카나리 로그(사용자 데스크톱): 주입 이벤트 0건** → 입력이 사용자 데스크톱으로 새지 않고 그냥 거부된다.
- 결론: **숨은 데스크톱에서는 `SendInput`이 동작하지 않는다**(유니코드 `KEYEVENTF_UNICODE`와 마우스 클릭은 같은 `SendInput` 경로라 같은 이유로 거부될 것이나, 위험을 피하려고 보내 보지 않았다 — **미검증이지만 추론 가능**). 입력 데스크톱을 숨은 데스크톱으로 `SwitchDesktop`하면 사용자의 화면·입력이 통째로 넘어가므로 목표에 반한다(시도하지 않음).

**숨은 데스크톱에서 되는 것 [실측]** (프로토타입 `desktop-*`):
- 사용자 화면·포커스에 전혀 나타나지 않는 별도 공간에 앱을 띄울 수 있다. 앱 창이 사용자 데스크톱에 뜨며 포커스를 가져가는 문제(앱 시작 시 창 활성화)가 사라진다.
- 같은 데스크톱에서 실행한 프로세스(`desktop-exec`가 `cmd /c powershell bg_external.ps1 …`을 그 데스크톱에 띄움)는 **UIA와 Win32 메시지를 그대로 쓴다**: WinForms `list`(Edit/Button/TitleBar 패턴 확인), `invoke`(→ 앱 로그 `BUTTON-CLICK`), UIA `set-value`, `WM_CHAR` 한글(`가나다` → `KEYPRESS U+AC00, U+B098, U+B2E4`, 텍스트 `가나다`).
- 사용자 데스크톱 프로세스가 숨은 창을 `PrintWindow(PW_RENDERFULLCONTENT)`로 캡처할 수 있다(400×300, 이미지 확인). 단, **데스크톱 핸들을 연 상태에서만** 가능하다(핸들 없이 `GetWindowRect`는 실패 — 같은 프로세스가 `OpenDesktop`한 뒤 열거·캡처해야 함).
- 구현상 함정: 새 프로세스가 창을 만들기 전에 데스크톱 핸들을 닫으면 데스크톱이 소멸해 프로세스가 죽는다. `DETACHED_PROCESS`로 띄운 powershell은 죽는다. `CREATE_NO_WINDOW`를 쓰지 않으면 자식이 호출자 콘솔·파이프를 물려받아 호출자의 출력 파이프가 자식 종료까지 닫히지 않는다(호출이 멈춘 것처럼 보임).
- 한계: UIA/메시지로 안 되는 앱(게임, Raw Input, 자체 렌더)은 숨은 데스크톱에서도 안 된다. 즉 **숨은 데스크톱은 "격리"일 뿐 "새로운 입력 수단"이 아니다.** 보안 정책상 hVNC 기법과 동일해 EDR 경보 가능성이 있다(<https://techcommunity.microsoft.com/blog/microsoftthreatprotectionblog/detect-suspicious-processes-running-on-hidden-desktops/4072322>).

**그 밖의 격리 후보 [미검증]**: Win10/11 가상 데스크톱(같은 입력 데스크톱 위의 화면 구획이므로 SendInput은 활성 가상 데스크톱 기준일 것으로 추정, 사용자 화면 전환을 요구해 목표에 반함), RDP 루프백·별도 Windows 세션(별도 입력 큐를 가진 세션이라 진짜 격리 입력이 가능할 것으로 **추정**하나 로컬 Windows 10 Pro에서 같은 사용자의 두 번째 대화형 세션은 불가, 원격 데스크톱 호스트 구성이 필요), Hyper-V/Windows Sandbox(VM 안은 독립 입력 큐라 확실히 격리됨 — Windows 10 Pro의 Sandbox는 기능 활성화가 필요하고 이 PC에서 확인하지 않음).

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
| WPF(PowerShell, `ShowActivated=false`) | UIA `invoke`×6 → `clicks=6`, `toggle`, `set-value`(한글), `select`, `scroll`(8.9%), `PrintWindow` 420×420 | 성공 | 불변 |
| Edge 렌더 위젯 | `Chrome_RenderWidgetHostHWND`에 `WM_LBUTTON*` → `clicks=1`, 클릭 후 `WM_CHAR abc` → 입력창 값 `abc` | 성공(주의점은 §3.1) | 불변 |
| Electron(GitHub Desktop 3.7.0, 임시 userData, 포트 9336) | `cdp-eval`(DOM 텍스트), `cdp-screenshot` | 성공 | 불변 |
| 숨은 데스크톱 `YrHidden` | `SendInput` F24 / 상대 이동 0 | **반환 0, ERROR_ACCESS_DENIED(5)**, 앱 입력 0건, 사용자 데스크톱 카나리 0건 | 불변 |
| 숨은 데스크톱 `YrAgent1` | `desktop-launch`→`desktop-exec`(UIA `invoke`, `WM_CHAR 가나다`)→`desktop-screenshot` | 성공(앱 로그 `BUTTON-CLICK`, `TEXT='가나다'`, PNG 400×300) | 불변 |
| 오입력 방지 | `-Title` 불일치/미지정, 존재하지 않는 요소, 없는 탭 | 명확한 한국어 오류, 종료 코드 2 | — |

미시험: Chrome(PC에 있으나 Edge로 대체), VS Code(미설치), Chromium에 한글 `WM_CHAR`, 숨은 데스크톱에서 마우스 클릭·유니코드 키 `SendInput`(같은 거부 경로로 추론, 사용자 화면 누출 위험 때문에 보내지 않음), 가상 데스크톱·RDP 루프백·VM.

**`-Guard`의 "변경됨" 판정에 대한 보정**: 이후 추가 시험에서 포그라운드 변경은 대부분 **`Start-Process`/새 콘솔로 호출자가 띄운 `powershell.exe` 콘솔 창이 잠깐 포그라운드를 가져갔다가 돌려주는 현상**임을 확인했다(앱을 건드리지 않고 14초간 포그라운드를 관찰하면 `Orca → Windows PowerShell(0.1s) → Orca(9.5s)`로 변했고 WPF 창은 활성화되지 않음). 즉 새 콘솔을 만드는 호출 방식 자체가 사용자 포커스를 흔들 수 있으므로 **이미 떠 있는 호스트(숨김 셸)에서 `&`로 호출**해야 한다. 앞 절의 "다른 활동이 일으킨 일시적 변화" 판단은 이 원인으로 정정한다. 커서 변화는 사용자의 실제 마우스 이동이다.

## 5. 대상 유형별 의사결정 표

신뢰도: ◎ 실측 성공, ○ 문서상 가능·미시험, △ 조건부, ✕ 불가. 포커스는 모두 "불필요"가 전제인 경로만 표에 넣었다.

| 대상 \ 동작 | 클릭 | 드래그 | 스크롤 | 키 | 텍스트·한글 | 스크린샷 | 구현 난이도 |
|---|---|---|---|---|---|---|---|
| Chromium/Electron/WebView2 (CDP) | ◎ | ○ (`mousePressed→Moved→Released`) | ◎ | ◎ | ◎ (`insertText`) | ◎ | 낮음 (포트·프로필 필요) |
| 네이티브 Win32 표준 컨트롤 (UIA) | ◎ Invoke/Toggle/Select | ✕ | ◎ Scroll 패턴 | ✕ | ◎ Value만 | △ (`PrintWindow`) | 낮음 |
| 네이티브 Win32 표준 컨트롤 (PostMessage) | ◎ BM_CLICK / WM_LBUTTON* | △ (이동 메시지 시퀀스, 앱 의존) | ◎ WM_VSCROLL | △ WM_KEYDOWN은 GetKeyState 불일치 | ◎ WM_CHAR/WM_SETTEXT | ◎ PrintWindow | 낮음 |
| WinForms | ◎ | ✕ | ◎ | △ | ◎ | ◎ | 낮음 |
| WPF / UWP / WinUI | ◎ (UIA, WPF·계산기 실측) | ✕ | ○ | ✕ | ○ Value 패턴 노출 시 | ◎ (UWP 실측) | 낮음 (자체 렌더라 PostMessage 불가, UIA 의존) |
| Chromium 렌더 위젯 (PostMessage, 차선책) | ◎ WM_LBUTTON* (DPR=1) | △ | △ | △ | ◎ WM_CHAR(영문, 클릭 선행 필요) | — | 낮음 |
| Electron (CDP) | ◎ (DOM·스크린샷 실측) | ○ | ○ | ○ | ○ | ◎ | 낮음 (포트 스위치 필요) |
| Qt / GTK / Java Swing | △ (접근성 브리지 활성화 필요) | ✕ | △ | ✕ | △ | ◎ PrintWindow | 중간 [미시험] |
| 게임 엔진 에디터·게임 (SDL/ImGui, Unity, Unreal, DirectInput) | ✕ UIA 트리 빈약 | ✕ | ✕ | ✕ GetAsyncKeyState/RawInput | ✕ | △ 캡처만 | **앱 협조 필요** (전용 메시지·플래그, 저장소 §6) |
| 위 어느 것도 안 되는 앱 + 숨은 데스크톱 | ✕ SendInput 거부(ERROR_ACCESS_DENIED) | ✕ | ✕ | ✕ | ✕ | ◎ PrintWindow | 격리만 가능, 입력 불가 |
| UAC/보안 데스크톱, 높은 무결성 프로세스 | ✕ (UIPI가 낮은 무결성 메시지 차단) [문서 일반론] | | | | | | 불가 |

## 6. 권장 구성

1. **Chromium 계열은 항상 CDP.** 에이전트가 앱을 직접 실행할 수 있으면 `--remote-debugging-port` + 임시 `--user-data-dir`로 띄운다. 사용자가 이미 쓰는 브라우저 탭에는 절대 연결하지 않는다.
2. **네이티브는 UIA 우선, PostMessage 보조.** `bg_external.ps1 -Action list`로 먼저 패턴 지원을 확인한다. Invoke/Value/Toggle/SelectionItem/Scroll이 있으면 UIA를, 없는 표준 컨트롤(메모장 Edit의 `WM_CHAR` 등)이면 PostMessage를 쓴다. 키 시퀀스·드래그·휠이 필요하면 앱 협조 없이는 하지 않는다.
3. **게임/자체 렌더 앱은 앱 협조.** 우리 엔진처럼 전용 메시지(`WM_APP+0x11/0x12`)를 받는 구조를 도입하거나, 그 앱에 CDP/UIA 브리지를 달 수 없으면 "자동 조작 불가"로 에이전트에게 알린다.
4. **UIA·메시지·CDP가 모두 안 통하는 앱(게임, Raw Input, 자체 렌더 위젯)은 같은 세션 안에서 사용자와 입력을 분리할 방법이 없다.** 숨은 데스크톱은 "격리"만 제공하고 SendInput을 거부한다(§3.4 실측). 선택지는 (a) 앱 협조(전용 메시지·테스트 훅·CDP류 브리지 — 우리 엔진 방식), (b) 입력 큐가 독립된 환경(VM·원격/별도 세션)에서 에이전트가 직접 입력을 쓰게 하는 것이다. (b)는 이번에 검증하지 못했고 구현 비용이 크므로 필요가 생길 때 별도 작업으로 한다.
4-1. **숨은 데스크톱의 용도**: 앱이 사용자 화면에 창을 띄우며 포커스를 뺏는 것을 막고 싶을 때 `desktop-launch` + `desktop-exec`(UIA·메시지) + `desktop-screenshot`으로 쓴다. EDR 경보 가능성이 있으므로 기본 경로로 권장하지 않는다.
5. **오입력 방지는 도구 기본값으로 강제**한다: 프로세스+창 제목 필수, 단일 일치, CDP는 localhost+탭 제목 필수.

## 7. 알려진 한계 (프로토타입)

- UIA 열거는 `FindAll(Descendants)` 후 이름 필터라서 항목이 수천 개인 트리(큰 리스트)에서는 느릴 수 있다.
- 첫 UIA 사용 시 interop DLL 생성에 수 초 걸린다(이후 캐시). `TypeLibConverter`는 .NET Framework 전용이라 PowerShell 7(.NET Core)에서는 동작하지 않는다.
- `Invoke`가 모달 대화상자를 띄우는 요소는 호출이 반환하지 않을 수 있다(시간 제한 없음).
- `win-screenshot`(`PrintWindow`)은 GPU 가속 자체 렌더 창(Vulkan 등)에서 빈 화면일 수 있다(미시험). Chromium은 `cdp-screenshot`을 쓴다.
- CDP `cdp-type`은 `Input.insertText`라 `keydown` 이벤트를 만들지 않는다. 이벤트가 필요한 폼에는 `cdp-key`를 병행한다.
- 드래그·수정키·IME 조합은 이 프로토타입 범위 밖이다.
- 숨은 데스크톱: 데스크톱 이름은 `Yr` 접두사만 허용한다. `desktop-launch`는 창이 생기거나 프로세스가 끝날 때까지(최대 30초) 반환하지 않으며, 만든 앱은 `Stop-Process -Id <pid>`로 직접 정리해야 한다(데스크톱은 마지막 프로세스가 끝나면 소멸). `desktop-exec`는 자식 `powershell`의 출력을 OEM 코드페이지로 읽는다.
