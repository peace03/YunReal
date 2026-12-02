# 협조하지 않는 외부 앱의 백그라운드 제어 조사와 프로토타입

- 작성: 2026-12-02, 환경: Windows 10 Pro 19045, Windows PowerShell 5.1, Edge(설치본), Orca computer-use 1.0.0
- 목표: YunReal 에이전트가 **사용자의 실제 마우스·키보드·포커스를 가져가지 않고**(`SendInput`, 좌표 클릭, 창 복원 금지) 앱의 협조 없이 임의 Windows 앱을 어디까지 조작할 수 있는가.
- 갱신: 2026-12-02(W4) — 데스크톱 에이전트 오픈소스 조사(§8), 격리 입력 실측(§3.5), Chromium 한글 `WM_CHAR`·VS Code 실측(§3.1·§3.3), `bg_external.ps1` v2(§2.2).
- 산출물: `scripts/bg_external.ps1`(프로토타입), 이 문서. 엔진의 `--bg-input` 경로(`docs/architecture/05-ai-bridge-and-mcp.md` §6)는 **앱이 협조하는** 경우이고, 이 문서는 **협조하지 않는** 앱을 다룬다.

표기: **[실측]** = 이 PC에서 직접 실행해 확인. **[문서]** = 1차 자료(공식 문서·소스)로 확인했으나 이 PC에서는 실행 안 함. **[미검증]** = 확인하지 못함.

## 1. 결론 요약

| 대상 | 1순위 | 보조 | 비고 |
|---|---|---|---|
| Chrome / Edge / Electron / WebView2 | **CDP** (`--remote-debugging-port`) | UIA(접근성 트리, 제한적) | OS 입력과 완전히 무관. 한글·스크린샷·스크롤 전부 [실측] 성공 |
| 네이티브 Win32/WinForms/WPF/UWP | **UIA 패턴**(Invoke/Value/Toggle/SelectionItem/Scroll) | Win32 `PostMessage`(BM_CLICK, WM_CHAR, WM_VSCROLL) | 둘 다 [실측] 성공. 앱이 패턴을 노출하지 않으면 PostMessage |
| 게임·자체 렌더 UI(ImGui/SDL, Unity, Unreal 등) | **앱 협조**(우리 엔진처럼 전용 메시지·플래그) | — | UIA·PostMessage는 입력 상태를 직접 읽는 앱에 통하지 않음 [문서] |
| 위가 모두 안 되고 "진짜" 입력만 받는 앱 | **별도 입력 환경: Windows Sandbox/VM 또는 자식 세션(Child Session)** | — | **숨은 데스크톱은 불가**(§3.4 실측: SendInput이 ERROR_ACCESS_DENIED). 이 PC에는 Sandbox·Hyper-V·WSL이 **모두 미설치**, RDP 루프백은 사용자 세션을 끊을 위험, 자식 세션은 관리자 1회 설정 필요(§3.5). 미설치라 이번에는 시험하지 못함 |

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
| **v2** 에이전트용 | `uia-snapshot` `win-info` `win-coords` `win-capture` `monitors` | `uia-snapshot`: 요소 트리를 `ref` 번호·AutomationId·패턴·가시성·사각형·중심점이 든 JSON으로 출력(`-Interactive`는 보이는 상호작용 요소만, `-MaxElements`, `-Out`). `win-capture`: 창 단위 `PrintWindow` 스크린샷 + 검은 화면/최소화/숨김/cloaked 경고, `-Annotate`는 `ref` 번호 상자(Set-of-Mark)를 그리고 `<out>.json`에 요소 목록을 저장. `win-info`: 창·클라이언트 사각형, 스크린샷→클라이언트 오프셋, DPI, 모니터, 최소화·cloaked·가상 데스크톱 상태. `win-coords`: 한 점을 세 좌표계로 변환. `monitors`: 모니터 배치·DPI |
| **v2** 지정 방식 | `-Ref N` (`invoke` `set-value` `get-value` `toggle` `select` `scroll` `expand`) | `uia-snapshot`과 같은 `-Depth`/`-MaxElements`로 직전에 뜬 번호로 요소를 지정. `-Name`을 함께 주면 이름이 다를 때 거절해 UI가 바뀌어 번호가 밀린 오입력을 막는다 |
| **v2** `send-text -Mode imechar` | `WM_IME_CHAR` | 완성형 한글 1글자=1메시지. 조합 과정(`compositionstart` 등)은 만들지 않는다(§3.1) |

예:
```powershell
# 계산기(UWP): 창은 ApplicationFrameHost 가 호스팅
bg_external.ps1 -Action invoke -Process ApplicationFrameHost -Title 계산기 -AutomationId num7Button -Guard
# 메모장: UIA Value 패턴 / Win32 WM_CHAR
bg_external.ps1 -Action set-value -Process notepad -Title "제목 없음" -ControlType Edit -Value "안녕"
bg_external.ps1 -Action send-text -Process notepad -Title "제목 없음" -ClassName Edit -Text "가나다"
# Edge: msedge --remote-debugging-port=9333 --user-data-dir=<임시 폴더> 로 띄운 뒤
bg_external.ps1 -Action cdp-click -Port 9333 -Title "내 페이지" -Selector "#btn" -Guard

# v2: 스냅샷 → 번호로 조작 → 번호 상자가 그려진 스크린샷
bg_external.ps1 -Action uia-snapshot -Process notepad -Title "제목 없음" -Interactive -Out snap.json   # 좌표는 기본 -CoordSpace window
bg_external.ps1 -Action invoke -Process MyApp -Title MyApp -Ref 3 -Name "저장*"                       # 번호가 밀렸으면 거절
bg_external.ps1 -Action win-capture -Process MyApp -Title MyApp -Annotate -Out cap.png                # 최소화·숨김 창이면 warnings 에 한계 표시
bg_external.ps1 -Action win-coords -Process MyApp -Title MyApp -X 120 -Y 80 -CoordSpace window       # 스크린샷 좌표 -> client(bg_input.ps1 의 X/Y)·screen
```

**좌표 규약(`-CoordSpace`, `bg_input.ps1`과 같은 이름·의미)**: `window` = 창 전체 캡처(`GetWindowRect`, 제목 표시줄·테두리 포함) 픽셀 — `win-capture` 스크린샷과 `uia-snapshot` 기본값. `client` = 창 클라이언트 영역 — `bg_input.ps1`의 X/Y. `screen` = 가상 화면 물리 픽셀. `client = window - clientOffsetInWindow`(이 PC의 일반 창은 8,31, `win-info`가 출력). 프로세스를 PerMonitorV2 DPI 인식으로 올려 UIA 사각형과 창 사각형이 같은 물리 픽셀을 쓴다. **[실측]** 이 PC는 모니터 1개(1920×1080, 100%)라서 다중 모니터·고DPI의 변환은 코드와 단위 변환만 확인했고 실기 시험은 못 했다. `-Guard`는 모든 새 액션에도 그대로 동작하며 SendInput 계열은 여전히 호출하지 않는다.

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
- **Chromium이 PostMessage를 받는가 [실측, Edge 임시 프로필]**: **받는다.** Edge 최상위 창의 자식 `Chrome_RenderWidgetHostHWND`에 `WM_LBUTTONDOWN/UP`을 보내 페이지 버튼이 눌렸고(`clicks=1`), 같은 HWND에 `WM_CHAR`를 보내 직전에 클릭해 둔 `<input>`에 `abc`가 입력됐다(`document.activeElement=inp`). 포그라운드는 사용자 창 그대로. 주의점: (1) 렌더 위젯 HWND는 창이 뜬 직후 한동안 없을 수 있다(첫 시도는 "자식 컨트롤 없음"으로 실패, 8초 뒤에는 존재). (2) 클릭으로 페이지 포커스를 먼저 줘야 `WM_CHAR`가 먹는다(포커스 없이 보낸 첫 시도는 입력 `""`). (3) 한글 `WM_CHAR`/`WM_IME_CHAR`: 이후 W4에서 **시험했고 동작**한다(아래 "Chromium 한글 재측정"). (4) 좌표는 CSS px × DPR(DPR=1에서만 확인). 그래도 Chromium에는 CDP가 훨씬 안정적이므로 CDP를 못 여는 Chromium 앱의 차선책으로만 본다.
- **Chromium 한글 재측정 [실측, 2026-12-02]** Edge(임시 프로필, 포트 9341, `file://` 페이지, DPR=1, Edge는 포그라운드 아님 — 포그라운드는 Orca). DOM에서 `keydown/keypress/input/composition*`을 기록하는 `<input>`과 클릭 카운터 버튼:
  - 자식 `Chrome_RenderWidgetHostHWND`: `WM_LBUTTONDOWN/UP`으로 버튼 `clicks 0→1`, 입력창 클릭으로 DOM 포커스. `WM_CHAR "가나"` → 값 `가나`, 이벤트는 `keypress`·`input` 글자당 1회(**`keydown`·`composition*` 없음**). `WM_IME_CHAR "다라"` → 입력됨. 이어 ASCII `ab`까지 합쳐 값이 정확히 `가나다라ab`(JS 비교 `true`).
  - **최상위 `Chrome_WidgetWin_1`**: `WM_CHAR "QQ"`·`WM_IME_CHAR "한"`도 같은 입력창에 도달(길이 8→11, 끝 `QQ한` 일치). 반면 최상위에 보낸 `WM_LBUTTONDOWN/UP`은 **무시**(`clicks` 불변). 즉 클릭은 자식 렌더 위젯 HWND로, 문자는 둘 다 가능.
  - **DOM 포커스가 편집 요소에 없으면 무시**: `blur()` 뒤 `WM_CHAR "ZZ"` → 값 `""`(activeElement=BODY). CDP `focus()` 뒤 같은 메시지 → `ZZ`. 따라서 "클릭 또는 CDP로 먼저 포커스" 규칙이 필요하다.
  - 한계: 한글 **조합 중간 상태**(ㅎ→하→한)와 `keydown`은 재현되지 않고 완성된 글자만 들어간다. 조합 이벤트를 검사하는 입력기(자동완성, 단축키, IME 감지 UI)에서는 동작이 다를 수 있다.
  - 문헌과의 상충: `trycua/cua`의 `would_be_silently_dropped`는 "Chromium 콘텐츠는 PostMessage를 조용히 버린다(#1623)"며 `background_unavailable`을 반환한다(`libs/cua-driver/rust/crates/platform-windows/src/input/delivery.rs`). 우리 환경(Edge, DOM 포커스 확보, 문자 메시지)에서는 도달했으므로 **[문헌 주장 ≠ 이 PC 실측]**으로 구분한다. 그들의 거절은 키 이벤트·창 비활성·렌더러 포커스 없음 같은 다른 조건을 포함한 보수적 판정으로 보이나 원인은 확인하지 못했다.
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
- [실측] **Electron**: 로컬에 있는 GitHub Desktop 3.7.0(Electron)을 **별도 `--user-data-dir`(임시) + `--remote-debugging-port=9336`**으로 새로 띄워(기존 사용자 인스턴스·Discord는 건드리지 않음) `/json`에서 페이지 목록을 얻고, `cdp-eval`로 DOM(`Sign in to GitHub.com` 버튼 텍스트)을 읽고 `cdp-screenshot`(80,170 bytes)까지 성공. 커서·포그라운드 불변. **VS Code는 이 PC에 없어 공식 portable zip(win32-x64-archive, 약 270MB)을 `%TEMP%`에 받아 풀었다**(설치 아님, 실험 후 삭제). **[실측, 2026-12-02]** VS Code 1.148.0(Electron 43.8.10, Chrome 150)을 `--user-data-dir`/`--extensions-dir` 임시 폴더 + `--remote-debugging-port=9342`로 **직접 새로 띄움**(사용자 VS Code는 없었고 건드리지 않음): `/json`에서 페이지 `a.txt - Visual Studio Code` 확인, `cdp-click`(Monaco `.view-lines`) → `cdp-key End` → `cdp-type " 한글 입력 😀"`로 편집기 2행에 정확히 표시(CDP 스크린샷으로 확인), `cdp-screenshot`·`PrintWindow`(1216×808, 비활성 상태에서도 전체 UI) 모두 성공. **OS 메시지는 실패**: 렌더 위젯에 `WM_CHAR "가ab"`, `WM_IME_CHAR "나"`를 보내고(CDP 클릭으로 편집기 포커스를 준 뒤) 편집기 텍스트를 확인했으나 3개 모두 반영되지 않음(`false,false,false`). 같은 메시지가 Edge 입력창에는 들어갔으므로 Monaco의 입력 경로가 posted 문자를 받지 않는 것으로 **관측**했을 뿐 원인은 규명하지 못했다. **UIA 트리는 `RootView/NonClientView/WinFrameView/ClientView`의 빈 Pane뿐**(접근성 비활성) — `--force-renderer-accessibility`로 열릴 수 있으나 **[미검증]**. 결론: VS Code는 **CDP만** 신뢰할 수 있다.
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

**그 밖의 격리 후보(가상 데스크톱·RDP 루프백·Sandbox·VM)는 §3.5에서 실측·조사했다.**

### 3.5 격리 입력 실측 결론 (W4, 2026-12-02)

원칙: 사용자 입력을 가로채지 않는 범위에서만 실측했고, **Windows 기능을 켜거나 재부팅이 필요한 변경, 새 계정 생성은 하지 않았다**(그래서 일부는 "조건 문서화"에 그친다). 아래 [실측]은 이 PC(Windows 10 Pro 19045, 모니터 1개), [문서]는 1차 자료, [타 프로젝트 주장]은 오픈소스 저자의 측정이며 이 PC에서 재현하지 않았다.

| 방식 | 이 PC 상태 [실측, 비관리자 확인] | 입력 격리(독립 `SendInput` 가능?) | 켜는 방법·비용 | 판정 |
|---|---|---|---|---|
| **Windows Sandbox** | `System32\WindowsSandbox.exe` 없음, `Get-Command` 없음 → **미설치**. 펌웨어 가상화 `Virtualization Enabled In Firmware: Yes`, VM Monitor Mode Extensions `Yes`, 에디션 Professional → 켤 수는 있음 | **예** [문서]: 하이퍼바이저가 별도 커널로 격리하는 일회용 VM. 호스트 `SendInput`은 샌드박스 창에 닿지 않고, 샌드박스 안에서는 독립 입력 큐. 단 호스트에서 샌드박스 안으로 입력을 주입하려면 **샌드박스 안에 에이전트 데몬**(cua는 `pywinsandbox` + `.wsb` 설정)이 있어야 함 | 관리자 PowerShell로 `Enable-WindowsOptionalFeature -Online -FeatureName Containers-DisposableClientVM -All` 후 **재부팅**. 요구: Win10 1903+ Pro/Ent/Edu, BIOS 가상화, RAM 4GB(권장 8), 디스크 1GB, 2코어(MS Learn `windows-sandbox-install`). 한 번에 **1개**만, 종료하면 상태 소멸(cua 블로그). 호스트 설치 앱·레지스트리 없음(앱을 샌드박스 안에서 설치해야 함) | **시험 못 함**(기능 미설치). 호스트에서 샌드박스 메모장으로 입력 주입이 되는지·입력 공간이 분리되는지는 [문서]로만 판단 |
| **Hyper-V** | `vmcompute`·`vmms` 서비스 없음 → **미설치** | 예(전체 VM) | `Enable-WindowsOptionalFeature Microsoft-Hyper-V-All` + 재부팅 + VM 이미지·OS 라이선스·RAM 2~4GB+ | 시험 못 함. 비용 가장 큼 |
| **WSL2 / WSLg** | `wsl --status`가 사용법 도움말만 출력 → 기능·배포판 **미설치** | 해당 없음 — WSLg는 *Linux* GUI 앱을 Windows 위에 띄우는 것이라 Windows 앱 제어 대상이 아님 | `wsl --install`(관리자·재부팅 가능) | 적용 대상 아님. Linux 빌드 시험용으로만 의미 |
| **Win10/11 가상 데스크톱** | 레지스트리 `VirtualDesktops` 키 없음 = 데스크톱 1개. **문서화된 API는 `IVirtualDesktopManager`의 3개(`IsWindowOnCurrentVirtualDesktop`, `GetWindowDesktopId`, `MoveWindowToDesktop`)뿐** — 데스크톱 생성·전환 API는 비문서(`IVirtualDesktopManagerInternal`, 빌드마다 IID가 바뀜: Windows-MCP `vdm/core.py`가 빌드별 IID 3종을 분기) | **아니오**: 같은 입력 데스크톱·세션이라 `SendInput`은 현재 보이는 가상 데스크톱 기준. 사용자 화면 전환이 필요해 목표에 반함 | 비문서 COM은 vtable 오호출 시 사용자 화면이 전환될 위험이 있어 **생성하지 않음** | 격리 입력으로는 **부적합**. 창 위치 분리 용도로만 의미 |
| **RDP 루프백(같은 PC 별도 세션)** | `fDenyTSConnections=1`(원격 접속 꺼짐), `TermService`·`SessionEnv`·`UmRdpService` 중지, `qwinsta`에 콘솔 세션 1개(`mbc`)뿐, `Remote Desktop Users` 비어 있음, 대화형으로 쓰는 로컬 계정은 `mbc` 1개(`CodexSandbox*`는 도구용) | 클라이언트 SKU(Win10/11 Pro)는 **동시 대화형 세션 1개**라서 루프백 접속 시 콘솔 세션이 잠기거나 끊긴다 [타 프로젝트 문서: `HLenu/hybrid-computer-use` ARCHITECTURE.md 표 4 "Win11 Client에서 세션 1을 끊는다, `termsrv.dll` 패치 없이는"]. 이 PC에서는 재현하지 않음 | 별도 계정 + 정책 변경(관리자) 필요 | **비추**(사용자 세션 훼손 위험). 아래 자식 세션이 같은 목적의 문서화된 대안 |
| **자식 세션(Child Session)** `WTSEnableChildSessions` + `MsTscAx.ConnectToChildSession` | `WTSIsChildSessionsEnabled`(읽기 전용 질의) = **False**, `fSingleSessionPerUser=1`. 전용 사용자 없음 → 미설정 | **예** [타 프로젝트 주장]: 호스트 세션을 끊지 않고 병렬 세션을 만들고, 그 안에서 실제 `SendInput` 클릭·유니코드 타이핑·드래그, UIA 메뉴, `BitBlt` 전체 화면 캡처가 통과했고 호스트의 포그라운드·사람 커서 간섭 0이라고 보고(Windows 11 IoT LTSC, RTX 4060 — 저자 실측) | **관리자 1회**: 전용 표준 로컬 사용자 생성 + `WTSEnableChildSessions`, 새 사용자 프로필 최초 로그인 30~60초(이후 5~12초, 유지 시 작업당 <10ms), 세션당 RAM 약 0.4~0.9GB, 부모 세션당 자식 세션 **1개**, 호스트 앱은 공유하나 프로필은 별도(앱 로그인·설정을 새로 해야 함). Microsoft가 Win11 "Agent Workspace"(`ConnectToAgentSession`)로 같은 구조를 준비 중이나 아직 비공개 [타 프로젝트 주장] | **시험 못 함**(새 계정·관리자 필요 → 작업 규칙). **게임·Raw Input 제3자 앱을 사용자와 분리해 진짜 입력으로 조작할 수 있는 유일하게 현실적인 호스트 내 후보** |
| **숨은 데스크톱** | §3.4 | **아니오**(SendInput 거부) | 관리자 불필요 | UIA·PostMessage 전용 격리. 타 프로젝트 `Orvii/doppel`도 같은 한계를 보고(수정키 조합 불가, 스토어 앱은 창이 안 열림, 드래그 없음) [타 프로젝트 주장] |

**[실측] 창 상태별 동작** — 직접 띄운 WinForms 시험 창(활성화 없이 표시, 포커스 불변)에서 최소화·숨김·cloaked 상태를 만들어 측정했다(가상 데스크톱의 창은 셸이 cloaked=2로 숨기므로 그 대리 시험이다. 실제 다른 가상 데스크톱은 만들지 못해 **[미검증]**):

| 창 상태 | UIA | `WM_CHAR` | `PrintWindow(PW_RENDERFULLCONTENT)` | 비고 |
|---|---|---|---|---|
| 정상(비활성) | `invoke`·`set-value` ◎ | ◎ | 420×300, 비검정 95.6% | `BM_CLICK` ◎. `WM_LBUTTON*`는 이 폼에서 불발(이전 측정과 상이, 앱·상태 의존) |
| 최소화(`SW_SHOWMINNOACTIVE`) | ◎(`invoke` 후 `clicks+1`, `set-value`) | ◎(`가나다` 도달) | **160×28 제목 표시줄만**(내용 없음). 창 사각형이 `-32000,-32000`로 바뀜 | `WM_LBUTTON*`도 불발. 내용 캡처는 복원 필요(사용자 화면 변화) |
| 숨김(`SW_HIDE`) | **요소 없음**(`일치하는 UIA 요소가 없습니다`) | ◎(도달) | 420×300이나 **비검정 0%**(검은 화면) | `IVirtualDesktopManager.GetWindowDesktopId` 실패(`0x8002802B`) |
| 셸 cloaked(`DWMWA_CLOAKED=2`, 중단된 UWP 계산기) | — | — | 336×541 성공이나 **스플래시 자리표시자 이미지**(내용 아님) | 다른 가상 데스크톱 창도 같은 cloaked 상태일 것으로 **추정** |

문헌 대조: `trycua/cua`는 같은 이유로 최소화 창 캡처를 거절하고(`capture.rs` 652~680행 주석: PrintWindow GDI 경로·BitBlt 모두 iconic 창에서 검은 비트맵, WGC도 거부) "먼저 복원하라"고 안내한다. 즉 **Windows Graphics Capture도 최소화 창은 못 잡는다**(문헌, 이 PC에서 WGC는 시험하지 않음 — WinRT 호출이 PowerShell 5.1에서 번거롭고 PrintWindow 결과로 한계가 이미 확인됨).

**정리: 어느 격리를 쓸 것인가**

1. 앱이 UIA/메시지/CDP로 통하면 **격리가 필요 없다**(§6). 포커스 탈취만 문제면 숨은 데스크톱.
2. 협조 불가 + Raw Input·SendInput만 받는 제3자 앱이면 **입력 큐가 분리된 환경**이 필요: (a) 자식 세션(호스트 앱 공유, 관리자 1회, 재부팅 불필요) → (b) Windows Sandbox(재부팅 1회, 일회용·앱 재설치) → (c) Hyper-V VM(최대 비용). 이번 PC는 셋 다 켜지 않았으므로 **실기 검증은 별도 작업**(사용자 승인 후 관리자 PowerShell로 설정).
3. 가상 데스크톱·RDP 루프백은 목적에 맞지 않는다(전자는 입력 격리 아님, 후자는 사용자 세션 훼손).
4. YunReal **자기 앱**(에디터·플레이어)은 이미 `--bg-input` 협조 경로가 있으므로 위 격리가 불필요하다. 격리는 **협조 불가 제3자 게임/앱을 대상으로 할 때만** 필요한 선택 기능이다.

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
| (W4) Edge 렌더 위젯, 한글 | `WM_CHAR 가나`·`WM_IME_CHAR 다라`·`WM_CHAR ab` → 값 `가나다라ab` 일치, 최상위 `Chrome_WidgetWin_1`에도 `WM_CHAR QQ`·`WM_IME_CHAR 한` 도달, 최상위 `WM_LBUTTON*`는 무시, `blur` 상태 `WM_CHAR`는 무시 | 성공(주의점 §3.1) | 포그라운드 Orca 유지 |
| (W4) VS Code 1.148.0(임시 프로필, 포트 9342) | CDP 클릭·`End`·`insertText " 한글 입력 😀"` 편집기에 정확히 반영, CDP 스크린샷·`PrintWindow` 1216×808 | 성공. `WM_CHAR`/`WM_IME_CHAR`는 편집기에 **미반영**, UIA는 빈 Pane | 포그라운드 Orca 유지 |
| (W4) WinForms 시험 창, 최소화·숨김·cloaked | §3.5 표 | UIA는 최소화에서만 ◎, `PrintWindow`는 최소화 160×28·숨김 검은 화면 | 불변 |
| (W4) `bg_external.ps1` v2 | `win-info`(클라이언트 오프셋 8,31 일치), `win-coords`(window 50,60 → client 42,29), `uia-snapshot -Interactive`(Go 버튼 window 18,41 = client 10,10 + 오프셋), `invoke -Ref 0 -Name Go`, `-Ref 1 -Name Go` → **번호 밀림 거절**, `win-capture -Annotate`(번호 상자 7개, 이미지 확인), 최소화 창 `win-capture` 경고 | 성공 | 불변 |

미시험: Chrome(PC에 있으나 Edge로 대체), 숨은 데스크톱에서 마우스 클릭·유니코드 키 `SendInput`(같은 거부 경로로 추론, 사용자 화면 누출 위험 때문에 보내지 않음), **실제 다른 가상 데스크톱의 창**(생성이 비문서 API), **RDP 루프백·자식 세션·Windows Sandbox·Hyper-V·WSL 안에서의 입력 주입**(기능 미설치, 켜려면 관리자·재부팅/새 계정), 다중 모니터·고DPI 실기. (Chromium 한글 `WM_CHAR`, VS Code는 W4에서 시험함.)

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
| Chromium 렌더 위젯 (PostMessage, 차선책) | ◎ 자식 위젯 WM_LBUTTON* (DPR=1), 최상위는 ✕ | △ | △ | △ | ◎ WM_CHAR·WM_IME_CHAR **한글 완성형**(DOM 포커스 선행 필요, 조합 이벤트 없음) | ◎ PrintWindow | 낮음 |
| Electron (CDP) | ◎ (DOM·스크린샷 실측) | ○ | ○ | ◎ (`End` 실측) | ◎ (`insertText`, VS Code 한글·이모지 실측) | ◎ | 낮음 (포트 스위치 필요) |
| VS Code (Monaco) OS 메시지 | ✕ | ✕ | — | ✕ | ✕ (`WM_CHAR`·`WM_IME_CHAR` 미반영) | ◎ PrintWindow | CDP만 사용. UIA는 빈 Pane |
| 최소화·숨김·cloaked 창 | △ UIA는 최소화만 ◎, 숨김은 요소 없음 | ✕ | △ | △ `WM_CHAR`는 도달 | △ | ✕ 최소화=제목 표시줄만, 숨김=검은 화면, cloaked=자리표시자 | 복원 없이는 캡처 불가(복원은 사용자 화면 변화) |
| Qt / GTK / Java Swing | △ (접근성 브리지 활성화 필요) | ✕ | △ | ✕ | △ | ◎ PrintWindow | 중간 [미시험] |
| 게임 엔진 에디터·게임 (SDL/ImGui, Unity, Unreal, DirectInput) | ✕ UIA 트리 빈약 | ✕ | ✕ | ✕ GetAsyncKeyState/RawInput | ✕ | △ 캡처만 | **앱 협조 필요** (전용 메시지·플래그, 저장소 §6) |
| 위 어느 것도 안 되는 앱 + 숨은 데스크톱 | ✕ SendInput 거부(ERROR_ACCESS_DENIED) | ✕ | ✕ | ✕ | ✕ | ◎ PrintWindow | 격리만 가능, 입력 불가 |
| 위 어느 것도 안 되는 앱 + 자식 세션/Sandbox/VM | ○ 별도 입력 큐에서 실제 SendInput [문서·타 프로젝트 주장, 이 PC 미시험] | ○ | ○ | ○ | ○ | ○ 세션 안 BitBlt/PrintWindow | 높음: 관리자 설정(자식 세션) 또는 재부팅·앱 재설치(Sandbox) |
| UAC/보안 데스크톱, 높은 무결성 프로세스 | ✕ (UIPI가 낮은 무결성 메시지 차단) [문서 일반론] | | | | | | 불가 |

## 6. 권장 구성

1. **Chromium 계열은 항상 CDP.** 에이전트가 앱을 직접 실행할 수 있으면 `--remote-debugging-port` + 임시 `--user-data-dir`로 띄운다. 사용자가 이미 쓰는 브라우저 탭에는 절대 연결하지 않는다.
2. **네이티브는 UIA 우선, PostMessage 보조.** `bg_external.ps1 -Action list`로 먼저 패턴 지원을 확인한다. Invoke/Value/Toggle/SelectionItem/Scroll이 있으면 UIA를, 없는 표준 컨트롤(메모장 Edit의 `WM_CHAR` 등)이면 PostMessage를 쓴다. 키 시퀀스·드래그·휠이 필요하면 앱 협조 없이는 하지 않는다.
3. **게임/자체 렌더 앱은 앱 협조.** 우리 엔진처럼 전용 메시지(`WM_APP+0x11/0x12`)를 받는 구조를 도입하거나, 그 앱에 CDP/UIA 브리지를 달 수 없으면 "자동 조작 불가"로 에이전트에게 알린다.
3-1. **에이전트용 관찰은 `uia-snapshot` + `win-capture -Annotate`**: 창 단위로 번호 상자가 그려진 스크린샷과 요소 JSON을 같은 좌표계(window)로 받아 `-Ref`로 조작한다. 스크린샷 좌표를 `bg_input.ps1`(client)에 쓰려면 `win-coords`로 변환한다. 최소화·숨김 창은 캡처 한계 경고가 나오므로 에이전트는 UIA 트리 또는 CDP로 대체한다.
4. **UIA·메시지·CDP가 모두 안 통하는 앱(게임, Raw Input, 자체 렌더 위젯)은 같은 세션 안에서 사용자와 입력을 분리할 방법이 없다.** 숨은 데스크톱은 "격리"만 제공하고 SendInput을 거부한다(§3.4 실측). 선택지는 (a) 앱 협조(전용 메시지·테스트 훅·CDP류 브리지 — 우리 엔진 방식), (b) 입력 큐가 독립된 환경(VM·원격/별도 세션)에서 에이전트가 직접 입력을 쓰게 하는 것이다. (b)는 W4에서 이 PC에 Sandbox·Hyper-V·WSL이 없고 RDP 루프백은 사용자 세션을 끊을 위험이 있음을 확인했다(§3.5). **필요가 생기면 자식 세션을 1순위 후보로, Windows Sandbox를 2순위로 별도 작업으로 검증**한다(둘 다 관리자 권한 설정이 필요하므로 사용자 승인 후).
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
- v2(`uia-snapshot`/`-Ref`): `ref`는 깊이 우선 순회 순번이라 UI가 바뀌면 밀린다. 같은 `-Depth`/`-MaxElements`로 직전에 뜬 번호에만 쓰고, 중요한 동작에는 `-Name`을 함께 줘 검증하게 한다. 요소 속성은 COM 호출이라 500개 기준 수 초가 걸릴 수 있다. 자체 렌더·접근성 비활성 앱(VS Code 등)은 요소가 거의 없다.
- v2(`win-capture`): `PrintWindow` 기반이라 최소화(제목 표시줄만)·숨김(검은 화면)·셸 cloaked(자리표시자) 창은 못 잡는다. Windows Graphics Capture·DXGI 경로는 구현하지 않았다(문헌상 WGC도 최소화 창 불가, DirectComposition 창에는 유용 — §8 cua).
- v2(좌표): 모니터 1개·100% DPI에서만 실측했다. 다중 모니터(음수 좌표)·고DPI는 PerMonitorV2 지정과 변환식으로만 대응하며 실기 검증 전이다.
- `send-text -Mode imechar`/`wmchar`: 완성형 글자만 전달하며 IME 조합 이벤트는 만들지 않는다.

## 8. 데스크톱 에이전트 오픈소스 비교 (W4, 2026-12-02)

방법: 각 저장소를 `git clone --depth 1`로 `%TEMP%`에 받아 **소스를 직접 읽었다**(문서·README만 본 것이 아니라 아래 파일을 열람). 커밋은 열람 시점 HEAD(전체 SHA는 근거 URL에 포함), 정리 후 클론은 삭제했다. 링크는 `https://github.com/<repo>/blob/<sha>/<path>` 형식이다. [소스] = 코드 열람, [문서] = README·설계 문서, [실측] = 이 PC 실행. 저장소 코드는 복사·번역하지 않았다(라이선스 때문에 아이디어만 인용).

| 프로젝트 (라이선스, 커밋) | (a) 입력 방식 | (b) 사용자 입력과의 격리 | (c) 스크린샷 | (d) 요소 식별 | 근거 |
|---|---|---|---|---|---|
| **trycua/cua** — `libs/cua-driver` (MIT, `ebc4ff7` 2026-12-02) | **기본 `background`**: UIA Invoke + `PostMessageW`(`WM_LBUTTON*`, `WM_CHAR`, `WM_KEYDOWN/UP`), 절대 전경화 안 함. 실패 시 구조화 오류 `background_unavailable`, 에이전트가 명시적으로 `foreground`(= `SetForegroundWindow` + `SendInput` 후 이전 전경 복원)로 재시도. UIPI 무결성 수준 검사 | **드라이버 자체는 격리 없음**(같은 데스크톱). 격리는 별도 층: Windows Sandbox(`pywinsandbox`, `.wsb`), Lume macOS VM, 클라우드 VM. Sandbox는 1개만 | **PrintWindow → 검은 화면 판정 → Windows.Graphics.Capture(HW) → WGC(WARP 소프트웨어) → 화면 영역 BitBlt** 순 폴백. 최소화(iconic) 창은 "먼저 복원하라"며 거절. 가려진 창은 WGC가 자기 표면을 읽어 가능 | UIA 트리(Windows)·AX(macOS), 선택 확장 `cua-perception`(OmniParser 계열 아이콘 검출, **AGPL 구성요소** 분리 고지), 픽셀 클릭은 1회용 `capture_id` 필수 | `…/platform-windows/src/input/mod.rs`, `…/input/delivery.rs`(delivery_mode·`would_be_silently_dropped`), `…/capture.rs`(폴백·iconic 거절), `libs/cua-driver/README.md`, `blog/windows-sandbox.md`, `…/tests/runners/windows-sandbox/README.md` |
| **CursorTouch/Windows-MCP** (MIT, `10c2564` 2026-11-30) | `uiautomation` 라이브러리의 `Click`/`SendKeys`(실제 `SendInput` 계열, 전경 창 대상), PowerShell·클립보드·레지스트리 도구 포함 | **격리 안 함 — 반대로 "데스크톱 소유권" 모델**: `WH_KEYBOARD_LL`/`WH_MOUSE_LL`·Raw Input으로 **물리 입력을 감지**(`LLKHF_INJECTED` 플래그로 AI 입력은 통과시킴)하고, 물리 입력 여부로 데스크톱 소유권을 AI와 사용자 사이에서 넘긴다(takeover 단축키·동의 UI·오버레이 모듈 존재). 도구를 DIRECT/POSSIBLE/OTHER로 분류(`control_policy.py`) | DXGI(`dxcam`)·`mss`·`PIL.ImageGrab` — **전체 화면/영역**, 창 단위 아님 | UIA 트리의 상호작용 요소에 **`[#N]` 라벨** + 같은 번호를 그린 주석 스크린샷(SoM), 스크롤 가능 영역·텍스트 요소 별도 목록. 가상 데스크톱은 비문서 `IVirtualDesktopManagerInternal`을 빌드별 IID 3종으로 분기(`vdm/core.py`) | `src/windows_mcp/desktop/service.py`(850·914행 `uia.Click`/`SendKeys`), `desktop/control_hooks.py`(84행), `desktop/control_win32.py`, `tools/control_policy.py`, `tree/views.py`(194행 `[#N]`), `desktop/screenshot.py`, `vdm/core.py` |
| **bytedance/UI-TARS-desktop** (Apache-2.0, `3ac2cb8` 2026-10-09) | `@computer-use/nut-js`(네이티브 입력 합성) + 클립보드 붙여넣기. 오퍼레이터 플러그인: `nut-js`, `browser-operator`(브라우저), `browserbase`, `adb` | **없음**(사용자 화면·입력을 그대로 사용). 원격·클라우드 오퍼레이터로 분리 가능 | Electron `desktopCapturer`(주 모니터 썸네일), 모델 입력 해상도로 축소 | **UIA 없음 — 순수 비전**(VLM이 픽셀 좌표를 출력, 액션 파서가 좌표 변환) | `apps/ui-tars/src/main/agent/operator.ts`, `packages/ui-tars/operators/`, `packages/ui-tars/action-parser` |
| **microsoft/UFO** (MIT, `eae3c0a` 2026-10-14) | `pywinauto` UIA 백엔드(`CONTROL_BACKEND=["uia"]` 기본)로 요소 조작 + 클릭은 `pyautogui.click`, 텍스트는 `set_edit_text`/`type_keys` → 실패 시 `pyautogui` 입력. 제어 전에 `set_focus()` 호출(**전경화**) | 로컬은 격리 없음(사용자 세션 공유). 다중 장치 오케스트레이션(Galaxy)·AIP로 원격 에이전트 분리 | `ImageGrab`, win32 `BitBlt`(연결 끊긴 RDP는 **전부 검은 화면**이라 검은 화면 판정 후 PrintWindow로 폴백) | **UIA 컨트롤 + 비전 하이브리드**: 컨트롤에 **번호 주석**(`AnnotationDecorator`, `annotation_type="number"`)을 그린 스크린샷을 LLM에 제공 | `ufo/automator/ui_control/controller.py`(65·132·182~248행), `…/screenshot.py`(225~300·508행), `config/config_schemas.py`(269행) |
| **simular-ai/Agent-S** (Apache-2.0, `c07f2b0` 2026-12-01) | LLM이 생성한 `pyautogui` 코드를 실행(`gui_agents/s1/aci/*OSACI.py`는 `pyautogui.click(...)` 문자열 생성) | 라이브러리: 없음. **앱(macOS)은 "Sandbox on This Mac" = Linux VM 안에서 도구 실행**, Windows 앱은 설치형(README) | 스크린샷 → 전용 그라운딩 모델(좌표 생성), `pytesseract` OCR 보조(`s3/agents/grounding.py`) | 비전 그라운딩(좌표 모델) + OCR. UIA 미사용 | `gui_agents/s1/aci/LinuxOSACI.py`, `gui_agents/s3/agents/grounding.py`(6·179·209행), `README.md`(8·91행) |
| **microsoft/OmniParser** (코드 `LICENSE`는 CC-BY-4.0, README 배지는 MIT, **가중치는 버전별 상이: `icon_detect_v3`=MIT(YOLOv9 기반), 이전 Ultralytics 기반은 AGPL**, `a255114` 2026-11-24) | 입력 없음 — **화면 파서**(스크린샷 → 요소 목록) | 해당 없음 | 입력은 스크린샷 | **SoM**: 상호작용 영역 검출(YOLO) + OCR + 아이콘 캡션(Florence/BLIP) → 번호가 붙은 박스와 텍스트 목록 | `README.md`(16·43·70행), `util/`, `omnitool/` |
| **mediar-ai/terminator** (MIT, `73a381c` 2026-06-01, **Windows 전용**) | UIA 패턴 `invoke`가 기본, 마우스·키는 `SendInput`(`platforms/windows/element.rs` 1002~1127·1725행) — README는 "커서·키보드를 가로채지 않는다"고 하나 키·절대 마우스 경로는 실제 입력 | 격리 없음. `vagrant/`에 **개발·테스트용 Windows VM** 구성, "수백 개의 Windows VM 없이" 병렬 실행을 홍보(클라우드) | `xcap` 크레이트(모니터·창 캡처), `screenshot.rs` | **UIA 트리 + 인덱스**: `tree_formatter.rs`가 YAML 식 트리에 1부터 인덱스를 붙임(role·name·bounds·selector), OmniParser·OCR·비전 항목도 합쳐 번호화. 선택자 `role:Button\|name:...`, `Id`, `Name` | `crates/terminator/src/tree_formatter.rs`, `selector.rs`, `platforms/windows/element.rs`, `README.md`(75·113행), `vagrant/` |
| **browser-use/browser-use** (MIT, `211fd14` 2026-11-29) | **CDP**(`Input.dispatch*`, DOM/AX 트리) — 브라우저 한정 | 브라우저 프로필·클라우드 브라우저 단위(OS 입력 무관) | CDP 스크린샷 | **AX 트리의 숫자 ID**(`bu.state()`, `bu.click(id)`, `bu.type(id, text)`), 하이라이트 | `browser_use/ax.py`(머리 주석), `repl/highlight.py` |
| **anthropics/anthropic-quickstarts** `computer-use-demo` (MIT, `4a4224b` 2026-11-06) | `xdotool`(X11) 명령 | **전용 Docker 컨테이너 + Xvfb 가상 디스플레이 + x11vnc** — 가장 강한 격리이나 **Linux 전용** | `gnome-screenshot`/`scrot` | 없음(픽셀 좌표를 해상도 스케일 변환) | `computer-use-demo/Dockerfile`(xvfb·x11vnc), `computer_use_demo/tools/computer.py`(126·155·259행) |
| **OpenInterpreter** (Apache-2.0, `6451a42` 2026-12-01) | 현재 저장소는 **Codex 기반 Rust CLI 포크**(`FORK_BRANDING.md`, `codex-rs/`)이며 과거 Python `computer` API(`pyautogui`+OCR)는 HEAD에 없음 → **조사 대상에서 제외**(과거 구현은 pyautogui 기반이라 기억하나 이번에 소스로 확인하지 못함) | — | — | — | `FORK_BRANDING.md` |
| **HLenu/hybrid-computer-use** (MIT, `97155a0` 2026-12-01) — *직접 검색으로 추가* | 4개 백엔드: **자식 세션**(실제 `SendInput`+UIA), **AppContainer+JobObject 샌드박스**(비GUI), **숨은 데스크톱**(PostMessage·UIA) | **전용 사용자의 자식 세션**(`WTSEnableChildSessions` + `MsTscAx`)으로 사용자 세션과 **동시·무간섭**(저자 실측: 포그라운드·커서 불변). 숨은 데스크톱은 SendInput 실패를 보고(우리 §3.4와 일치) | 자식 세션 안 `BitBlt`·JPEG 캡처(1280×800 P50 약 32ms) | UIA `inspectUI`(CacheRequest, 27요소 P50 5.6~12ms) | `ARCHITECTURE.md`(7~31·47~55·63~67행), `README.md` |
| **Orvii/doppel** (MIT, `9dfd2e3` 2026-10-08) — *직접 검색으로 추가* | 숨은 데스크톱에서 `WM_CHAR`·`WM_LBUTTON*` posted 메시지(`backend/computer/mesaj.py`는 물리 커서를 못 움직임을 소스 검사로 시험) | 두 번째 데스크톱 객체(자체 창 목록·포커스·커서). 한계: 스토어 앱 창 안 뜸, `Ctrl+S` 등 수정키 조합 불가, 드래그 없음 | `PrintWindow`, 숨은 데스크톱 전 창을 초당 8프레임 합성해 보여주는 "에이전트 책상" 창 | 스크린샷 기반(UIA 미확인) | `README.md` |

(이 표의 `trycua/cua`·`Windows-MCP`·`UFO`·`UI-TARS`·`Agent-S`·`OmniParser`·`terminator`·`browser-use`·`quickstarts` 링크 예: `https://github.com/trycua/cua/blob/ebc4ff72b3c4d87af8359548a1b18a70b42c00e8/libs/cua-driver/rust/crates/platform-windows/src/capture.rs`, `https://github.com/CursorTouch/Windows-MCP/blob/10c2564cc8c3f27e0f753050839c165c036f1667/src/windows_mcp/desktop/control_hooks.py`, `https://github.com/microsoft/UFO/blob/eae3c0a8d168c47cb10df0652e293e092eda1078/ufo/automator/ui_control/screenshot.py`, `https://github.com/bytedance/UI-TARS-desktop/blob/3ac2cb8d946d78d5ff92ad17b318eaafa18c178c/apps/ui-tars/src/main/agent/operator.ts`, `https://github.com/simular-ai/Agent-S/blob/c07f2b0596a40f9e8988212b52320c980444682a/gui_agents/s3/agents/grounding.py`, `https://github.com/microsoft/OmniParser/blob/a25511420c0785b4d1b92c0809aabf29cbb01285/README.md`, `https://github.com/mediar-ai/terminator/blob/73a381c0c1c33eda55f2c0ecb1d918bf5ec7561a/crates/terminator/src/tree_formatter.rs`, `https://github.com/browser-use/browser-use/blob/211fd14d6db10abbe843c2da8b567274776910f0/browser_use/ax.py`, `https://github.com/anthropics/anthropic-quickstarts/blob/4a4224bdf0e9cfb3332167b69c90457403813625/computer-use-demo/computer_use_demo/tools/computer.py`, `https://github.com/HLenu/hybrid-computer-use/blob/97155a01b7f955d8f8f63145feb5d288583626a9/ARCHITECTURE.md`, `https://github.com/Orvii/doppel/blob/9dfd2e3c6bac5e6685862065fce04e7126f6b261/README.md`. Windows Sandbox 요건: <https://learn.microsoft.com/en-us/windows/security/application-security/application-isolation/windows-sandbox/windows-sandbox-install>, 개요: <https://learn.microsoft.com/en-us/windows/security/application-security/application-isolation/windows-sandbox/windows-sandbox-overview> — WebFetch 대신 `r.jina.ai` 리더로 열람. 사용자가 말한 "mxrch류"는 GitHub 검색으로 대응 저장소를 찾지 못해(`mxrch` 이름 검색 결과 없음) 키워드 검색(`computer use windows uiautomation agent`, `windows sandbox computer use agent`)으로 위 두 곳을 추가했다. 열람하지 못한 것: 한 가지 — `MoveWindowToDesktop`의 "호출 프로세스 소유 창만 이동 가능" 제한 문구는 learn.microsoft.com 해당 메서드 페이지를 Jina로 열었으나 해당 문장을 찾지 못해 **미확인**(문서화된 API라 우리 코드에서는 이동을 쓰지 않고 상태 조회만 한다).)

### 8.1 공통 패턴과 시사점

1. **입력은 세 계층의 사다리**다. 가장 앞선 설계(`trycua/cua`)는 UIA/PostMessage를 기본으로 하고, 안 통하면 **에이전트에게 오류를 돌려 명시적으로** `foreground`(SetForegroundWindow+SendInput 후 복원)를 선택하게 한다. 조용히 전경화하지 않는 점이 핵심이다. 반면 `UFO`·`Windows-MCP`·`terminator`·`UI-TARS`·`Agent-S`는 사용자 입력과 같은 실제 입력(`SendInput`/`pyautogui`)을 쓰며 사용자와의 충돌을 **격리가 아니라 소유권·인계**(Windows-MCP) 또는 무시로 처리한다.
2. **진짜 격리는 별도 환경으로만** 만든다: 컨테이너+Xvfb(Anthropic 데모, Linux), Windows Sandbox/VM(cua), Linux VM(Agent-S 앱), 자식 세션(hybrid-computer-use). 숨은 데스크톱(doppel, hybrid)은 PostMessage·UIA 전용이라는 점에서 우리 §3.4 실측과 같은 결론이다.
3. **캡처는 폴백 사슬**이 표준: PrintWindow → "검은 화면?" 판정 → WGC → (WARP) → 화면 영역 BitBlt. 최소화 창은 어느 쪽도 못 잡아 복원을 요구한다. 연결 끊긴 RDP의 BitBlt는 전부 검다(UFO).
4. **요소 식별은 번호 매기기**로 수렴: UIA 트리 `[#N]`(Windows-MCP)·번호 주석(UFO)·인덱스 트리(terminator)·AX ID(browser-use)·SoM 박스(OmniParser). 비전 전용(UI-TARS, Agent-S)은 좌표 모델에 의존한다.
5. **안전장치**: 입력 모드를 호출마다 명시(cua), 무결성 수준(UIPI) 사전 검사(cua), 사용자 물리 입력 감지·인계(Windows-MCP), 도구 분류표(Windows-MCP `control_policy.py`), 1회용 `capture_id`로 오래된 스크린샷 좌표 클릭 방지(cua).

### 8.2 YunReal에 적용한 것 / 적용할 것 / 적용하지 않을 것

**적용함(W4, `bg_external.ps1` v2)**
- 번호 매긴 UIA 스냅샷(`uia-snapshot`, `-Ref`) — terminator·Windows-MCP·UFO의 공통 패턴. 이름 검증(`-Name`)으로 번호가 밀린 오입력을 막는 것은 우리 `-Title` 단일 일치 원칙의 연장.
- 창 단위 `win-capture` + 검은 화면·최소화·숨김·cloaked **경고**(cua의 폴백 사슬 중 PrintWindow 단계와 검은 화면 판정). `-Annotate`로 Set-of-Mark 번호 상자(UFO·OmniParser식) — 비전 모델에 요소 번호와 픽셀을 함께 줄 수 있다.
- 좌표 규약 `-CoordSpace window|client|screen`과 `win-coords`: 스크린샷(window) → `bg_input.ps1`(client) 변환, PerMonitorV2 DPI 인식.
- `WM_IME_CHAR` 모드, 클래스명이 `*.BUTTON.*`인 WinForms 버튼에 `BM_CLICK`, `send-text`가 `-Text`를 컨트롤 캡션 필터로 오해해 첫 자식 창으로 보내던 **버그 수정**(최상위 창 직접 전송 가능).
- 입력 모드를 호출자가 명시하고 조용히 전경화하지 않는 철학(cua `delivery_mode`)은 이미 `bg_external.ps1`의 기본값(SendInput 미사용)과 일치.

**후속으로 적용할 가치가 있는 것(이번 범위 밖)**
- **자식 세션 기반 격리 백엔드**(HLenu 방식): 협조 불가 제3자 게임을 실제 `SendInput`으로 사용자와 무간섭 조작하는 현실적 경로. 관리자 설정·전용 계정이 필요하므로 사용자 승인 후 별도 작업으로 PoC.
- `WGC` 캡처 폴백(가려진 창, DirectComposition 창): PowerShell 5.1에서는 WinRT 사용이 번거로워 C++/Rust 쪽 도구로 옮길 때 고려.
- `capture_id` 식 오래된 스크린샷 좌표 클릭 방지: 스크린샷에 일련번호·창 사각형 해시를 붙여 `bg_input.ps1`이 창이 이동·크기 변경됐으면 거절.
- UIPI 무결성 수준 사전 검사(대상 프로세스가 더 높으면 PostMessage가 조용히 버려짐을 오류로 알림).

**적용하지 않는 것과 이유**
- 실제 입력 + 소유권/물리 입력 감지(Windows-MCP): 우리 목표가 "사용자 입력을 가로채지 않음"이라 사용자가 손대면 AI를 멈추는 방식은 취지가 다르다(저수준 후킹 비용·EDR 경보 가능성도 있음).
- `pyautogui`/`nut-js`/`xdotool` 실제 입력 계열(UFO·UI-TARS·Agent-S·quickstarts·terminator 일부): 사용자 마우스·포커스를 사용한다.
- 비전 전용 그라운딩(UI-TARS·Agent-S)과 OmniParser 직접 도입: 모델·가중치 라이선스(AGPL 이력)·GPU 비용 문제. UIA/CDP가 통하는 앱에서는 불필요하고, 필요하면 `win-capture -Annotate` 이미지를 외부 파서에 넘기면 된다.
- 컨테이너+Xvfb(Anthropic 데모): Linux 전용이라 Windows 앱 제어에 부적합. Linux 빌드 시험에만 참고.
- `trycua/cua`·`UFO` 등 코드 직접 가져오기: 코드는 복사하지 않았고 아이디어만 반영했다(MIT/Apache라도 복사 시 고지 필요).
