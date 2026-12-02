[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet(
        "list", "invoke", "set-value", "get-value", "toggle", "select", "scroll", "expand", "win-screenshot",
        "click-control", "send-text", "get-text", "win-scroll",
        "desktop-launch", "desktop-exec", "desktop-list", "desktop-screenshot",
        "cdp-list", "cdp-click", "cdp-type", "cdp-key", "cdp-scroll", "cdp-eval", "cdp-screenshot",
        "uia-snapshot", "win-info", "win-coords", "win-capture", "monitors")]
    [string]$Action,

    # ---- 대상 지정 (필수) ----
    # UIA/Win32 계열: 프로세스 이름(확장자 제외)과 창 제목(부분 일치)을 둘 다 줘야 동작한다.
    # UWP 계산기처럼 ApplicationFrameHost 가 창을 호스팅하는 앱은 -Process ApplicationFrameHost.
    [string]$Process = "",
    [string]$Title = "",

    # ---- UIA 요소 지정 ----
    [string]$Name = "",          # 요소 이름 (와일드카드 * 허용)
    [string]$AutomationId = "",
    [string]$ControlType = "",   # Button, Edit, Document, ListItem ...
    [int]$Index = 0,             # 여러 개가 일치할 때 n번째 (0부터)
    [string]$Value = "",         # set-value 값 (한글 가능)
    [ValidateSet("up", "down", "left", "right")]
    [string]$Direction = "down", # scroll / win-scroll / cdp-scroll
    [ValidateSet("line", "page")]
    [string]$Amount = "line",
    [switch]$Collapse,           # expand: 접기
    [int]$Depth = 4,             # list: 트리 깊이

    # ---- Win32 컨트롤 지정 ----
    [string]$ClassName = "",     # 자식 컨트롤 클래스 (Button, Edit, RichEdit20W ...). 비우면 최상위 창
    [string]$Text = "",          # click-control: 컨트롤 캡션 / send-text: 보낼 문자열 / cdp-type: 삽입 문자열
    [int]$X = -1,                # 클라이언트 좌표 (컨트롤 기준). -1이면 중앙
    [int]$Y = -1,
    [ValidateSet("wmchar", "settext", "imechar")]
    [string]$Mode = "wmchar",    # send-text 방식

    # ---- CDP (Chromium 계열) ----
    [int]$Port = 0,              # --remote-debugging-port
    [string]$Selector = "",      # CSS 선택자 (cdp-click / cdp-type 포커스)
    [string]$Key = "",           # cdp-key: Enter, Backspace, Tab, Escape, ArrowDown ...
    [string]$Expression = "",    # cdp-eval
    [string]$Out = "",           # *-screenshot 저장 경로 (PNG)
    [int]$Delta = 300,           # cdp-scroll 픽셀

    # ---- 숨은 데스크톱 (desktop-*) ----
    [string]$DesktopName = "",   # 반드시 "Yr" 로 시작 (사용자의 Default 데스크톱 오조작 방지)
    [string]$Command = "",       # desktop-launch: 실행할 명령줄 / desktop-exec: 숨은 데스크톱 안에서 돌릴 bg_external.ps1 인자

    # ---- v2: 에이전트용 스냅샷·캡처·좌표 (uia-snapshot / win-info / win-coords / win-capture / monitors) ----
    [int]$Ref = -1,              # uia-snapshot 의 ref 번호로 요소 지정 (invoke/set-value/... 에서 -Name/-AutomationId 대신). 같은 -Depth/-MaxElements 로 뜬 직후에만 유효
    [int]$MaxElements = 500,     # uia-snapshot 요소 상한
    [switch]$Interactive,        # uia-snapshot: 상호작용 가능(패턴 있음)하고 화면에 보이는 요소만 출력 (ref 번호는 전체 순회 기준이라 불변)
    [switch]$Annotate,           # win-capture: 상호작용 요소에 ref 번호 상자를 그린다 (Set-of-Mark)
    [ValidateSet("window", "client", "screen")]
    [string]$CoordSpace = "window",   # window=창 전체 캡처 픽셀(스크린샷 기준) / client=클라이언트(bg_input.ps1 의 X/Y) / screen=가상 화면

    # 동작 전후 GetCursorPos / GetForegroundWindow 가 같은지 검사해 출력한다 (실패 시 종료 코드 3).
    [switch]$Guard
)

# 협조하지 않는 "다른 앱"을 사용자의 마우스·키보드·포커스를 뺏지 않고 제어하는 프로토타입.
# 조사 결과와 한계는 docs/research/background-input-external-apps.md 참고.
#
# 세 가지 경로:
#   (a) UIA   : list / invoke / set-value / get-value / toggle / select / scroll / expand
#               (UI Automation 패턴 호출. 포커스·마우스 불필요. 앱이 UIA 패턴을 노출해야 함)
#   (b) Win32 : click-control(BM_CLICK 또는 WM_LBUTTON*) / send-text(WM_CHAR 유니코드 또는 WM_SETTEXT) / win-scroll(WM_VSCROLL)
#               + win-screenshot(PrintWindow). 표준 Win32 컨트롤 앱(메모장 등)용
#   (c) CDP   : cdp-list / cdp-click / cdp-type / cdp-key / cdp-scroll / cdp-eval / cdp-screenshot
#               (Chrome/Edge/Electron 을 --remote-debugging-port 로 띄운 경우. OS 입력과 완전히 무관)
#
#   (d) 숨은 데스크톱: desktop-launch / desktop-exec / desktop-list / desktop-screenshot
#               CreateDesktop 으로 만든 별도 데스크톱에 앱을 띄워 사용자 화면·포커스와 완전히 분리한다.
#               주의: 입력 데스크톱이 아니므로 SendInput 은 불가(실측: 반환 0, ERROR_ACCESS_DENIED).
#               그 안에서는 (a)(b) 경로를 desktop-exec 로 실행해야 한다 (창 메시지·UIA 는 같은 데스크톱 프로세스만 가능).
#
#   (e) v2 에이전트용: uia-snapshot(번호 부여 JSON) / win-info / win-coords / win-capture(-Annotate) / monitors, 요소 지정 -Ref N.
#               좌표는 -CoordSpace window(창 전체 스크린샷)|client(bg_input.ps1 X/Y)|screen. 한계는 문서 §2.2·§7 참고.
#
# 안전 원칙
#   - SendInput / SetCursorPos / SetForegroundWindow / AttachThreadInput 을 쓰지 않는다 (사용자 입력 장치·포커스 불변).
#   - UIA/Win32 는 -Process 와 -Title 을 모두 명시해야 하고, 정확히 한 개의 창이 일치할 때만 동작한다.
#   - CDP 는 127.0.0.1 의 -Port 와 -Title(탭 제목 또는 URL 부분 일치)을 명시해야 한다.
#
# 예)
#   bg_external.ps1 -Action list    -Process notepad -Title "제목 없음"
#   bg_external.ps1 -Action set-value -Process notepad -Title "제목 없음" -ControlType Document -Value "안녕"
#   bg_external.ps1 -Action invoke  -Process ApplicationFrameHost -Title 계산기 -AutomationId num7Button
#   bg_external.ps1 -Action send-text -Process notepad -Title "제목 없음" -ClassName Edit -Text "가나다"
#   bg_external.ps1 -Action cdp-click -Port 9333 -Title "테스트" -Selector "#btn" -Guard

$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Drawing

if (-not ("YrExt" -as [type])) {
    Add-Type -Language CSharp -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class YrExt {
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, EnumProc p, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", EntryPoint = "PostMessageW")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, string l, uint flags, uint timeout, out IntPtr res);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageTimeoutSb(IntPtr h, uint m, IntPtr w, StringBuilder l, uint flags, uint timeout, out IntPtr res);
    public static string GetText(IntPtr h) {
        IntPtr n; SendMessageTimeoutSb(h, 0x000E, IntPtr.Zero, null, 2, 2000, out n);   // WM_GETTEXTLENGTH
        var sb = new StringBuilder((int)n + 1); IntPtr r;
        SendMessageTimeoutSb(h, 0x000D, (IntPtr)(sb.Capacity), sb, 2, 2000, out r);       // WM_GETTEXT
        return sb.ToString();
    }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    public static string Cls(IntPtr h) { var s = new StringBuilder(256); GetClassNameW(h, s, 256); return s.ToString(); }
    public static string Txt(IntPtr h) { var s = new StringBuilder(512); GetWindowTextW(h, s, 512); return s.ToString(); }
    public static uint Pid(IntPtr h) { uint p; GetWindowThreadProcessId(h, out p); return p; }
    public static List<IntPtr> Tops() { var l = new List<IntPtr>(); EnumWindows((h, x) => { l.Add(h); return true; }, IntPtr.Zero); return l; }
    public static List<IntPtr> Kids(IntPtr p) { var l = new List<IntPtr>(); EnumChildWindows(p, (h, x) => { l.Add(h); return true; }, IntPtr.Zero); return l; }
}
"@
}

function Fail([string]$msg) { Write-Error $msg; exit 2 }

# ---------------------------------------------------------------- 대상 창 찾기 (Process + Title 필수)
function Get-TargetWindow {
    if (-not $Process -or -not $Title) { Fail "-Process 와 -Title 을 모두 지정해야 합니다 (오입력 방지). 예: -Process notepad -Title '제목 없음'" }
    $want = $Process -replace '\.exe$', ''
    $hits = @()
    foreach ($h in [YrExt]::Tops()) {
        $t = [YrExt]::Txt($h)
        if (-not $t -or $t -notlike "*$Title*") { continue }
        $p = Get-Process -Id ([YrExt]::Pid($h)) -ErrorAction SilentlyContinue
        if ($p -and $p.ProcessName -ieq $want) { $hits += [pscustomobject]@{ Hwnd = $h; Title = $t; Pid = $p.Id } }
    }
    if ($hits.Count -eq 0) { Fail "일치하는 창이 없습니다: process=$want title='*$Title*'" }
    if ($hits.Count -gt 1) {
        $hits | ForEach-Object { Write-Host ("  후보: hwnd=0x{0:X} pid={1} '{2}'" -f [int64]$_.Hwnd, $_.Pid, $_.Title) }
        Fail "창이 $($hits.Count)개 일치합니다. -Title 을 더 구체적으로 지정하십시오."
    }
    return $hits[0].Hwnd
}

# ---------------------------------------------------------------- UIA (네이티브 IUIAutomation COM)
# 왜 .NET System.Windows.Automation 이 아닌가: PowerShell 5.1 의 관리형 UIA 래퍼는 WinForms/클래식 Edit 를 패턴 없는
# 빈 Pane 으로만 보여준다(실측: 메모장 Edit, WinForms Button 모두 Pane, 패턴 0개). 네이티브 UIAutomationCore 의
# 타입 라이브러리에서 interop 어셈블리를 한 번 생성해(외부 의존성 없음, .NET Framework 내장 TypeLibConverter)
# 캐시해 두고, 그 위에 얇은 C# 래퍼(YrUia)를 둔다.
function Initialize-Uia {
    $dir = Join-Path $env:LOCALAPPDATA "YunReal\bg_external"
    $dll = Join-Path $dir "Interop.UIA.dll"
    if (-not (Test-Path $dll)) {
        New-Item -ItemType Directory -Force $dir | Out-Null
        if (-not ("YrTlb" -as [type])) {
            Add-Type -TypeDefinition @"
using System; using System.Reflection; using System.Runtime.InteropServices; using System.Runtime.InteropServices.ComTypes;
public class YrSink : ITypeLibImporterNotifySink {
    public void ReportEvent(ImporterEventKind k, int c, string m) {}
    public Assembly ResolveRef(object typeLib) {
        return new TypeLibConverter().ConvertTypeLibToAssembly(typeLib, "Interop.Ref" + Guid.NewGuid().ToString("N") + ".dll", 0, new YrSink(), null, null, null, null);
    }
}
public static class YrTlb {
    [DllImport("oleaut32.dll", CharSet = CharSet.Unicode, PreserveSig = false)]
    static extern void LoadTypeLibEx(string f, int regkind, [MarshalAs(UnmanagedType.Interface)] out object lib);
    public static void Build(string name) {
        object lib; LoadTypeLibEx("UIAutomationCore.dll", 2, out lib);
        var ab = (System.Reflection.Emit.AssemblyBuilder)new TypeLibConverter().ConvertTypeLibToAssembly(lib, name, 0, new YrSink(), null, null, "UIAutomationClient", null);
        ab.Save(name);   // 현재 작업 디렉터리에 저장되므로 호출 전에 CurrentDirectory 를 바꾼다
    }
}
"@
        }
        $old = [Environment]::CurrentDirectory
        try { [Environment]::CurrentDirectory = $dir; [YrTlb]::Build("Interop.UIA.dll") } finally { [Environment]::CurrentDirectory = $old }
    }
    [void][Reflection.Assembly]::LoadFrom($dll)
    if (-not ("YrUia" -as [type])) {
        Add-Type -ReferencedAssemblies $dll -TypeDefinition @"
using System; using System.Collections.Generic; using System.Text; using System.Text.RegularExpressions;
using UIAutomationClient;
public static class YrUia {
    static IUIAutomation ui;
    static IUIAutomation U() { if (ui == null) ui = new CUIAutomationClass(); return ui; }
    static readonly string[] CT = { "Button","Calendar","CheckBox","ComboBox","Edit","Hyperlink","Image","ListItem","List","Menu","MenuBar","MenuItem","ProgressBar","RadioButton","ScrollBar","Slider","Spinner","StatusBar","Tab","TabItem","Text","ToolBar","ToolTip","Tree","TreeItem","Custom","Group","Thumb","DataGrid","DataItem","Document","SplitButton","Window","Pane","Header","HeaderItem","Table","TitleBar","Separator","SemanticZoom","AppBar" };
    static readonly int[] PatProp = { 30031, 30043, 30041, 30036, 30034, 30028, 30040, 30044 };   // Is*PatternAvailable
    static readonly string[] PatName = { "Invoke","Value","Toggle","SelectionItem","Scroll","ExpandCollapse","Text","Window" };
    public static string CtName(int id) { int i = id - 50000; return (i >= 0 && i < CT.Length) ? CT[i] : id.ToString(); }
    public static int CtId(string n) {
        for (int i = 0; i < CT.Length; i++) if (string.Equals(CT[i], n, StringComparison.OrdinalIgnoreCase)) return 50000 + i;
        throw new ArgumentException("알 수 없는 ControlType: " + n);
    }
    static bool Has(IUIAutomationElement e, int prop) { try { return (bool)e.GetCurrentPropertyValue(prop); } catch { return false; } }
    public static string Pats(IUIAutomationElement e) {
        var l = new List<string>();
        for (int i = 0; i < PatProp.Length; i++) if (Has(e, PatProp[i])) l.Add(PatName[i]);
        return string.Join(",", l.ToArray());
    }
    public static string Dump(IntPtr hwnd, int depth) {
        var sb = new StringBuilder();
        Walk(U().ElementFromHandle(hwnd), 0, depth, sb);
        return sb.ToString();
    }
    static void Walk(IUIAutomationElement p, int lv, int max, StringBuilder sb) {
        if (lv > max) return;
        var w = U().ControlViewWalker;
        var c = w.GetFirstChildElement(p);
        while (c != null) {
            sb.AppendLine(new string(' ', lv * 2) + CtName(c.CurrentControlType) + " name='" + c.CurrentName + "' id='" + c.CurrentAutomationId + "' class='" + c.CurrentClassName + "' [" + Pats(c) + "]");
            Walk(c, lv + 1, max, sb);
            c = w.GetNextSiblingElement(c);
        }
    }
    public static IUIAutomationElement Find(IntPtr hwnd, string name, string id, string ctype, int index, out int count) {
        var a = U();
        var root = a.ElementFromHandle(hwnd);
        IUIAutomationCondition cond = a.CreateTrueCondition();
        if (!string.IsNullOrEmpty(id)) cond = a.CreateAndCondition(cond, a.CreatePropertyCondition(30011, id));
        if (!string.IsNullOrEmpty(ctype)) cond = a.CreateAndCondition(cond, a.CreatePropertyCondition(30003, CtId(ctype)));
        var all = root.FindAll(TreeScope.TreeScope_Descendants, cond);
        Regex re = null;
        if (!string.IsNullOrEmpty(name)) re = new Regex("^" + Regex.Escape(name).Replace("\\*", ".*").Replace("\\?", ".") + "$", RegexOptions.IgnoreCase | RegexOptions.Singleline);
        var hits = new List<IUIAutomationElement>();
        for (int i = 0; i < all.Length; i++) { var e = all.GetElement(i); if (re == null || re.IsMatch(e.CurrentName ?? "")) hits.Add(e); }
        count = hits.Count;
        if (hits.Count == 0 || index >= hits.Count) return null;
        return hits[index];
    }
    // 요소를 찾아 동작을 수행한다 (COM 객체를 PowerShell 로 되돌리면 인터페이스 형이 사라지므로 C# 안에서 끝낸다)
    public static string Op(string op, IntPtr hwnd, string name, string id, string ctype, int index, string arg, bool flag) {
        if (string.IsNullOrEmpty(name) && string.IsNullOrEmpty(id) && string.IsNullOrEmpty(ctype))
            throw new ArgumentException("요소 지정이 필요합니다: -Name / -AutomationId / -ControlType 중 하나 이상");
        int count;
        var e = Find(hwnd, name, id, ctype, index, out count);
        if (count == 0) throw new InvalidOperationException("일치하는 UIA 요소가 없습니다 (name='" + name + "' id='" + id + "' type='" + ctype + "'). -Action list 로 확인하십시오.");
        if (e == null) throw new InvalidOperationException("-Index " + index + " 범위 초과 (일치 " + count + "개)");
        string note = (count > 1 && index == 0) ? " (" + count + "개 일치, 첫 번째 사용; -Index 로 선택)" : "";
        string d = Describe(e);
        switch (op) {
            case "invoke": Invoke(e); return "invoke 완료: " + d + note;
            case "set-value": SetValue(e, arg); return "set-value 완료: " + d + " <- " + arg.Length + "자" + note;
            case "get-value": return GetValue(e);
            case "toggle": return "toggle 완료: " + d + " 상태=" + Toggle(e) + note;
            case "select": Select(e); return "select 완료: " + d + note;
            case "scroll": return "scroll 완료: " + d + " " + Scroll(e, arg, flag) + note;
            case "expand": return "expand/collapse 완료: " + d + " 상태=" + Expand(e, flag) + note;
        }
        throw new ArgumentException(op);
    }
    public static string Describe(IUIAutomationElement e) { return CtName(e.CurrentControlType) + " '" + e.CurrentName + "'"; }
    static object Pat(IUIAutomationElement e, int id, string label) {
        object o = null;
        try { o = e.GetCurrentPattern(id); } catch { }
        if (o == null) throw new InvalidOperationException("이 요소는 " + label + " 패턴을 지원하지 않습니다 (" + Describe(e) + " [" + Pats(e) + "])");
        return o;
    }
    public static void Invoke(IUIAutomationElement e) { ((IUIAutomationInvokePattern)Pat(e, 10000, "Invoke")).Invoke(); }
    public static void SetValue(IUIAutomationElement e, string v) { ((IUIAutomationValuePattern)Pat(e, 10002, "Value")).SetValue(v); }
    public static string GetValue(IUIAutomationElement e) {
        object o = null;
        try { o = e.GetCurrentPattern(10002); } catch { }
        if (o != null) return ((IUIAutomationValuePattern)o).CurrentValue;
        try { o = e.GetCurrentPattern(10014); } catch { }
        if (o != null) return ((IUIAutomationTextPattern)o).DocumentRange.GetText(-1);
        return e.CurrentName;
    }
    public static string Toggle(IUIAutomationElement e) { var p = (IUIAutomationTogglePattern)Pat(e, 10015, "Toggle"); p.Toggle(); return p.CurrentToggleState.ToString(); }
    public static void Select(IUIAutomationElement e) { ((IUIAutomationSelectionItemPattern)Pat(e, 10010, "SelectionItem")).Select(); }
    public static string Expand(IUIAutomationElement e, bool collapse) {
        var p = (IUIAutomationExpandCollapsePattern)Pat(e, 10005, "ExpandCollapse");
        if (collapse) p.Collapse(); else p.Expand();
        return p.CurrentExpandCollapseState.ToString();
    }
    // dir: up/down/left/right, page: 큰 증가량
    public static string Scroll(IUIAutomationElement e, string dir, bool page) {
        var p = (IUIAutomationScrollPattern)Pat(e, 10004, "Scroll");
        var no = ScrollAmount.ScrollAmount_NoAmount;
        var inc = page ? ScrollAmount.ScrollAmount_LargeIncrement : ScrollAmount.ScrollAmount_SmallIncrement;
        var dec = page ? ScrollAmount.ScrollAmount_LargeDecrement : ScrollAmount.ScrollAmount_SmallDecrement;
        switch (dir) {
            case "down": p.Scroll(no, inc); break;
            case "up": p.Scroll(no, dec); break;
            case "right": p.Scroll(inc, no); break;
            default: p.Scroll(dec, no); break;
        }
        return string.Format("세로 {0:F1}% 가로 {1:F1}%", p.CurrentVerticalScrollPercent, p.CurrentHorizontalScrollPercent);
    }
}
"@
    }
}

function Invoke-UiaOp([IntPtr]$hwnd, [string]$op, [string]$arg = "", [bool]$flag = $false) {
    if ($Ref -ge 0) {   # uia-snapshot 번호로 지정. -Name 을 같이 주면 번호가 밀리지 않았는지 검증한다
        Initialize-Snap
        try { Write-Output ([YrSnap]::OpByRef($op, $hwnd, $Depth, $MaxElements, $Ref, $Name, $arg, $flag)) }
        catch { Fail ($_.Exception.GetBaseException().Message) }
        return
    }
    Initialize-Uia
    try { Write-Output ([YrUia]::Op($op, $hwnd, $Name, $AutomationId, $ControlType, $Index, $arg, $flag)) }
    catch { Fail ($_.Exception.GetBaseException().Message) }
}

# ---------------------------------------------------------------- Win32 자식 컨트롤
function Get-TargetControl([IntPtr]$top) {
    if (-not $ClassName -and -not ($Action -eq "click-control" -and $Text)) { return $top }   # send-text 의 -Text 는 보낼 문자열이므로 컨트롤 선택에 쓰지 않는다(이전에는 첫 자식 컨트롤로 샜음)
    $m = @(foreach ($h in [YrExt]::Kids($top)) {
        if ($ClassName -and ([YrExt]::Cls($h) -notlike $ClassName)) { continue }
        if ($Action -eq "click-control" -and $Text -and ([YrExt]::Txt($h) -notlike $Text)) { continue }
        $h
    })
    if ($m.Count -eq 0) { Fail "일치하는 Win32 자식 컨트롤이 없습니다 (class='$ClassName' text='$Text')" }
    if ($Index -ge $m.Count) { Fail "-Index $Index 범위 초과 (일치 $($m.Count)개)" }
    return $m[$Index]
}

function Make-Lparam([int]$x, [int]$y) { [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF)) }

# ---------------------------------------------------------------- CDP
function Get-CdpTarget {
    if ($Port -le 0) { Fail "-Port (--remote-debugging-port) 를 지정하십시오" }
    if (-not $Title) { Fail "-Title (탭 제목 또는 URL 부분 문자열)을 지정하십시오 (오입력 방지)" }
    $list = Invoke-RestMethod -Uri "http://127.0.0.1:$Port/json" -TimeoutSec 5
    $m = @($list | Where-Object { $_.type -eq "page" -and (($_.title -like "*$Title*") -or ($_.url -like "*$Title*")) })
    if ($m.Count -eq 0) { Fail "일치하는 페이지가 없습니다: title/url='*$Title*' (cdp-list 로 확인)" }
    if ($m.Count -gt 1) { $m | ForEach-Object { Write-Host "  후보: $($_.title) $($_.url)" }; Fail "페이지가 $($m.Count)개 일치합니다. -Title 을 구체화하십시오." }
    return $m[0]
}

$script:ws = $null; $script:cdpId = 0
function Open-Cdp([string]$url) {
    $script:ws = New-Object System.Net.WebSockets.ClientWebSocket
    $script:ws.ConnectAsync([Uri]$url, [Threading.CancellationToken]::None).GetAwaiter().GetResult() | Out-Null
}
function Receive-Cdp {
    $buf = New-Object byte[] 65536
    $ms = New-Object IO.MemoryStream
    do {
        $r = $script:ws.ReceiveAsync([ArraySegment[byte]]::new($buf), [Threading.CancellationToken]::None).GetAwaiter().GetResult()
        $ms.Write($buf, 0, $r.Count)
    } until ($r.EndOfMessage)
    [Text.Encoding]::UTF8.GetString($ms.ToArray())
}
function Call-Cdp([string]$method, $params = @{}) {
    $script:cdpId++
    $id = $script:cdpId
    $json = @{ id = $id; method = $method; params = $params } | ConvertTo-Json -Depth 10 -Compress
    $bytes = [Text.Encoding]::UTF8.GetBytes($json)
    $script:ws.SendAsync([ArraySegment[byte]]::new($bytes), [System.Net.WebSockets.WebSocketMessageType]::Text, $true, [Threading.CancellationToken]::None).GetAwaiter().GetResult() | Out-Null
    while ($true) {
        $msg = Receive-Cdp | ConvertFrom-Json
        if ($msg.id -eq $id) {
            if ($msg.error) { Fail "CDP 오류 ($method): $($msg.error.message)" }
            return $msg.result
        }
    }
}
function Get-SelectorCenter([string]$sel) {
    $js = "(()=>{const e=document.querySelector($(ConvertTo-Json $sel -Compress));if(!e)return null;e.scrollIntoView({block:'center',inline:'center'});const r=e.getBoundingClientRect();return {x:r.left+r.width/2,y:r.top+r.height/2}})()"
    $r = Call-Cdp "Runtime.evaluate" @{ expression = $js; returnByValue = $true }
    if (-not $r.result.value) { Fail "선택자와 일치하는 요소가 없습니다: $sel" }
    return $r.result.value
}
$script:vk = @{ Enter = 13; Tab = 9; Backspace = 8; Escape = 27; ArrowLeft = 37; ArrowUp = 38; ArrowRight = 39; ArrowDown = 40; Delete = 46; Home = 36; End = 35; PageUp = 33; PageDown = 34 }


if (-not ("YrDesk" -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -Language CSharp -TypeDefinition @"
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public static class YrDesk {
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateDesktopW(string n, IntPtr d, IntPtr dm, uint f, uint a, IntPtr sa);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr OpenDesktopW(string n, uint f, bool inh, uint a);
    [DllImport("user32.dll")] static extern bool CloseDesktop(IntPtr h);
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumDesktopWindows(IntPtr d, EnumProc p, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessW(string app, StringBuilder cmd, IntPtr pa, IntPtr ta, bool inh, uint fl, IntPtr env, string dir, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr h, uint ms);
    static bool HasWindow(IntPtr desk) {
        bool found = false;
        EnumDesktopWindows(desk, (w, x) => { var s = new StringBuilder(8); if (GetWindowTextW(w, s, 8) > 0 && IsWindowVisible(w)) found = true; return true; }, IntPtr.Zero);
        return found;
    }
    [StructLayout(LayoutKind.Sequential)] struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO { public int cb; public string r, lpDesktop, t; public int x, y, xs, ys, xc, yc, fill, flags; public short show, r2; public IntPtr r2p, hi, ho, he; }
    [StructLayout(LayoutKind.Sequential)] struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int pid, tid; }
    const uint GENERIC_ALL = 0x10000000;
    // 데스크톱 객체는 마지막 핸들과 그 위 프로세스가 사라지면 소멸한다. 프로세스를 띄운 뒤 핸들만 닫는다.
    public static int Launch(string name, string cmd) {
        IntPtr h = CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, GENERIC_ALL, IntPtr.Zero);
        if (h == IntPtr.Zero) throw new Exception("CreateDesktop 실패: " + Marshal.GetLastWin32Error());
        try {
            var si = new STARTUPINFO(); si.cb = Marshal.SizeOf(si); si.lpDesktop = "WinSta0\\" + name;
            PROCESS_INFORMATION pi;
            if (!CreateProcessW(null, new StringBuilder(cmd), IntPtr.Zero, IntPtr.Zero, false, 0x08000000, IntPtr.Zero, null, ref si, out pi))   // CREATE_NO_WINDOW: 부모 콘솔을 물려받지 않게 함(안 그러면 호출자 파이프가 자식 종료까지 닫히지 않는다). DETACHED_PROCESS 는 powershell 이 죽어서 불가(실측)
                throw new Exception("CreateProcess 실패: " + Marshal.GetLastWin32Error());
            CloseHandle(pi.hThread);
            // 새 프로세스가 창을 만들거나 종료하기 전에 데스크톱 핸들을 닫으면 데스크톱이 소멸해 프로세스가 죽는다(실측). 창이 생길 때까지 대기.
            for (int i = 0; i < 150; i++) {
                if (WaitForSingleObject(pi.hProcess, 200) == 0) break;
                if (HasWindow(h)) break;
            }
            CloseHandle(pi.hProcess);
            return pi.pid;
        } finally { CloseDesktop(h); }
    }
    public static List<string> Windows(string name) {
        IntPtr h = OpenDesktopW(name, 0, false, GENERIC_ALL);
        if (h == IntPtr.Zero) throw new Exception("데스크톱 '" + name + "' 을(를) 열 수 없습니다(없거나 비어서 소멸): " + Marshal.GetLastWin32Error());
        var l = new List<string>();
        try {
            EnumDesktopWindows(h, (w, x) => { var s = new StringBuilder(256); GetWindowTextW(w, s, 256); if (s.Length > 0 && IsWindowVisible(w)) l.Add(((long)w).ToString() + "|" + s.ToString()); return true; }, IntPtr.Zero);
        } finally { CloseDesktop(h); }
        return l;
    }
    public static string CaptureTitle(string name, string title, string path) {
        IntPtr d = OpenDesktopW(name, 0, false, GENERIC_ALL);
        if (d == IntPtr.Zero) throw new Exception("데스크톱 '" + name + "' 을(를) 열 수 없습니다: " + Marshal.GetLastWin32Error());
        try {
            var hits = new List<IntPtr>();
            EnumDesktopWindows(d, (w, x) => { var s = new StringBuilder(256); GetWindowTextW(w, s, 256); if (IsWindowVisible(w) && s.ToString().IndexOf(title, StringComparison.OrdinalIgnoreCase) >= 0) hits.Add(w); return true; }, IntPtr.Zero);
            if (hits.Count != 1) throw new Exception("제목 '*" + title + "*' 창이 " + hits.Count + "개입니다 (정확히 1개여야 함)");
            IntPtr w2 = hits[0]; RECT r; GetWindowRect(w2, out r); int cw = r.R - r.L, ch = r.B - r.T;
            if (cw <= 0 || ch <= 0) throw new Exception("창 크기를 얻지 못했습니다");
            var bmp = new System.Drawing.Bitmap(cw, ch); var g = System.Drawing.Graphics.FromImage(bmp); IntPtr dc = g.GetHdc();
            bool ok = PrintWindow(w2, dc, 2); g.ReleaseHdc(dc); g.Dispose();
            bmp.Save(path, System.Drawing.Imaging.ImageFormat.Png); bmp.Dispose();
            return cw + "x" + ch + " PrintWindow=" + ok;
        } finally { CloseDesktop(d); }
    }
}
"@
}

# ================================================================ v2 (오픈소스 조사 후 추가): 창 정보·좌표 변환·창 캡처·UIA 스냅샷
# 좌표 규약(-CoordSpace, bg_input.ps1 과 같은 이름·의미):
#   window = 창 전체 캡처(GetWindowRect, 제목 표시줄·테두리 포함)의 픽셀. (0,0) = 창 왼쪽 위. win-capture 스크린샷이 이 좌표계다.
#   client = 창 클라이언트 영역. bg_input.ps1 의 X/Y 와 같다. client = window - clientOffset (win-info 의 clientOffsetInWindow)
#   screen = 가상 화면 물리 픽셀(다중 모니터면 음수 가능)
# 프로세스를 PerMonitorV2 DPI 인식으로 올려, DPI 배율·다중 모니터에서도 UIA/창 좌표가 물리 픽셀로 일치하게 한다.
if (-not ("YrWin2" -as [type])) {
    Add-Type -ReferencedAssemblies System.Drawing -Language CSharp -TypeDefinition @"
using System; using System.Collections.Generic; using System.Drawing; using System.Runtime.InteropServices; using System.Text;
[ComImport, Guid("a5cd92ff-29be-454c-8d04-d82879fb3f1b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IYrVdm {
    [PreserveSig] int IsWindowOnCurrentVirtualDesktop(IntPtr h, out bool on);
    [PreserveSig] int GetWindowDesktopId(IntPtr h, out Guid id);
    [PreserveSig] int MoveWindowToDesktop(IntPtr h, ref Guid id);
}
public static class YrWin2 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct MONITORINFOEX { public int cb; public RECT mon, work; public uint flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string dev; }
    delegate bool MonProc(IntPtr m, IntPtr dc, ref RECT r, IntPtr d);
    [DllImport("user32.dll")] static extern bool SetProcessDpiAwarenessContext(IntPtr c);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr h, uint f);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern bool GetMonitorInfoW(IntPtr m, ref MONITORINFOEX i);
    [DllImport("user32.dll")] static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonProc p, IntPtr d);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
    [DllImport("shcore.dll")] static extern int GetDpiForMonitor(IntPtr m, int type, out uint x, out uint y);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int sz);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT v, int sz);
    public static void EnableDpi() { try { SetProcessDpiAwarenessContext((IntPtr)(-4)); } catch { } }   // PER_MONITOR_AWARE_V2
    public static int[] Rect(IntPtr h) { RECT r; GetWindowRect(h, out r); return new int[] { r.L, r.T, r.R - r.L, r.B - r.T }; }
    public static int[] ClientOrigin(IntPtr h) { var p = new POINT(); ClientToScreen(h, ref p); return new int[] { p.X, p.Y }; }
    public static int[] ClientSize(IntPtr h) { RECT r; GetClientRect(h, out r); return new int[] { r.R, r.B }; }
    public static int[] FrameRect(IntPtr h) { RECT r; if (DwmGetWindowAttribute(h, 9, out r, 16) != 0) return Rect(h); return new int[] { r.L, r.T, r.R - r.L, r.B - r.T }; }   // DWMWA_EXTENDED_FRAME_BOUNDS
    public static bool Iconic(IntPtr h) { return IsIconic(h); }
    public static bool Visible(IntPtr h) { return IsWindowVisible(h); }
    public static int Cloaked(IntPtr h) { int v; if (DwmGetWindowAttribute(h, 14, out v, 4) != 0) return -1; return v; }   // 0=아님, 1=앱, 2=셸(다른 가상 데스크톱·중단된 UWP), 4=상속
    public static uint Dpi(IntPtr h) { try { return GetDpiForWindow(h); } catch { return 96; } }
    // IVirtualDesktopManager(문서화된 COM). 반환: "current" / "other" / "unknown"
    public static string VdmState(IntPtr h, out string desktopId) {
        desktopId = "";
        try {
            var v = (IYrVdm)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("aa509086-5ca9-4c25-8f95-589d3c07b48a")));
            bool on; Guid id;
            if (v.IsWindowOnCurrentVirtualDesktop(h, out on) != 0) return "unknown";
            if (v.GetWindowDesktopId(h, out id) == 0) desktopId = id.ToString();
            return on ? "current" : "other";
        } catch { return "unknown"; }
    }
    static List<IntPtr> Mons() { var l = new List<IntPtr>(); EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero, (IntPtr m, IntPtr dc, ref RECT r, IntPtr d) => { l.Add(m); return true; }, IntPtr.Zero); return l; }
    static string MonLine(int i, IntPtr m) {
        var mi = new MONITORINFOEX(); mi.cb = Marshal.SizeOf(mi); GetMonitorInfoW(m, ref mi);
        uint dx = 96, dy = 96; try { GetDpiForMonitor(m, 0, out dx, out dy); } catch { }
        return i + "|" + mi.mon.L + "," + mi.mon.T + "," + (mi.mon.R - mi.mon.L) + "," + (mi.mon.B - mi.mon.T) + "|" + dx + "|" + ((mi.flags & 1) != 0 ? "primary" : "") + "|" + mi.dev;
    }
    public static List<string> Monitors() { var l = new List<string>(); var ms = Mons(); for (int i = 0; i < ms.Count; i++) l.Add(MonLine(i, ms[i])); return l; }
    public static string MonitorOf(IntPtr h) { var ms = Mons(); IntPtr m = MonitorFromWindow(h, 2); for (int i = 0; i < ms.Count; i++) if (ms[i] == m) return MonLine(i, m); return "||||"; }
    // PrintWindow(PW_RENDERFULLCONTENT) 캡처 + 검은 화면 비율. 최소화·숨김·DirectComposition 은 한계가 있다(문서 참조).
    public static Bitmap Capture(IntPtr h, out bool ok, out double nonBlackPct) {
        RECT r; GetWindowRect(h, out r); int w = r.R - r.L, hh = r.B - r.T;
        if (w <= 0 || hh <= 0) throw new Exception("창 크기를 얻지 못했습니다");
        var bmp = new Bitmap(w, hh); var g = Graphics.FromImage(bmp); IntPtr dc = g.GetHdc();
        ok = PrintWindow(h, dc, 2); g.ReleaseHdc(dc); g.Dispose();
        long nb = 0, tot = 0;
        for (int y = 0; y < hh; y += 4) for (int x = 0; x < w; x += 4) { var p = bmp.GetPixel(x, y); tot++; if (p.R + p.G + p.B > 0) nb++; }
        nonBlackPct = tot == 0 ? 0 : 100.0 * nb / tot;
        return bmp;
    }
}
"@
}
[YrWin2]::EnableDpi()
$script:BoundXY = ($PSBoundParameters.ContainsKey("X") -and $PSBoundParameters.ContainsKey("Y"))   # Invoke-Action 안에서는 $PSBoundParameters 가 비므로 스크립트 수준에서 기록

function Get-WindowGeometry([IntPtr]$h) {
    $r = [YrWin2]::Rect($h); $co = [YrWin2]::ClientOrigin($h); $cs = [YrWin2]::ClientSize($h); $fr = [YrWin2]::FrameRect($h)
    $desk = ""; $vd = [YrWin2]::VdmState($h, [ref]$desk)
    $mon = [YrWin2]::MonitorOf($h).Split("|")
    $dpi = [YrWin2]::Dpi($h)
    [ordered]@{
        hwnd = ("0x{0:X}" -f [int64]$h); class = [YrExt]::Cls($h); title = [YrExt]::Txt($h); pid = [YrExt]::Pid($h)
        windowRect = [ordered]@{ x = $r[0]; y = $r[1]; w = $r[2]; h = $r[3] }                 # 화면 좌표. win-capture 스크린샷 크기 = w x h
        clientOrigin = [ordered]@{ x = $co[0]; y = $co[1] }                                    # 화면 좌표
        clientSize = [ordered]@{ w = $cs[0]; h = $cs[1] }
        clientOffsetInWindow = [ordered]@{ x = $co[0] - $r[0]; y = $co[1] - $r[1] }            # 스크린샷(window) 좌표 - 이 값 = client 좌표 (bg_input.ps1 의 X/Y)
        visibleFrameOffsetInWindow = [ordered]@{ x = $fr[0] - $r[0]; y = $fr[1] - $r[1]; w = $fr[2]; h = $fr[3] }   # 보이지 않는 테두리(Win10 약 7px) 제외 프레임
        dpi = $dpi; scale = [math]::Round($dpi / 96.0, 2)
        monitor = [ordered]@{ index = $mon[0]; rect = $mon[1]; dpi = $mon[2]; primary = ($mon[3] -eq "primary") }
        iconic = [YrWin2]::Iconic($h); visible = [YrWin2]::Visible($h); cloaked = [YrWin2]::Cloaked($h)
        virtualDesktop = $vd; virtualDesktopId = $desk
    }
}

# 한 점을 -CoordSpace 기준으로 받아 세 좌표계 값을 모두 돌려준다
function Convert-WindowPoint([IntPtr]$h, [int]$px, [int]$py, [string]$space) {
    $r = [YrWin2]::Rect($h); $co = [YrWin2]::ClientOrigin($h)
    switch ($space) {
        "window" { $wx = $px; $wy = $py }
        "client" { $wx = $px + ($co[0] - $r[0]); $wy = $py + ($co[1] - $r[1]) }
        "screen" { $wx = $px - $r[0]; $wy = $py - $r[1] }
    }
    [ordered]@{
        window = [ordered]@{ x = $wx; y = $wy }
        client = [ordered]@{ x = $wx - ($co[0] - $r[0]); y = $wy - ($co[1] - $r[1]) }
        screen = [ordered]@{ x = $wx + $r[0]; y = $wy + $r[1] }
    }
}

# UIA 스냅샷(번호 부여 트리). 에이전트용: JSON, ref 번호 = 깊이 우선 순회 순번(필터와 무관하게 고정)
function Initialize-Snap {
    Initialize-Uia
    if ("YrSnap" -as [type]) { return }
    $dll = Join-Path $env:LOCALAPPDATA "YunReal\bg_external\Interop.UIA.dll"
    Add-Type -ReferencedAssemblies $dll, System.Drawing -Language CSharp -TypeDefinition @"
using System; using System.Collections.Generic; using System.Drawing; using System.Text; using System.Text.RegularExpressions;
using UIAutomationClient;
public class SnapEl {
    public int Ref, Depth, X, Y, W, H; public string Type, Name, Id, Cls, Pats; public bool Enabled, Offscreen, Interactive;
    public IUIAutomationElement E;
}
public static class YrSnap {
    static IUIAutomation ui;
    static IUIAutomation U() { if (ui == null) ui = new CUIAutomationClass(); return ui; }
    // YrUia 는 Add-Type 인메모리 어셈블리라 다른 Add-Type 에서 참조할 수 없어, 필요한 도우미를 여기에 둔다.
    static readonly string[] CT = { "Button","Calendar","CheckBox","ComboBox","Edit","Hyperlink","Image","ListItem","List","Menu","MenuBar","MenuItem","ProgressBar","RadioButton","ScrollBar","Slider","Spinner","StatusBar","Tab","TabItem","Text","ToolBar","ToolTip","Tree","TreeItem","Custom","Group","Thumb","DataGrid","DataItem","Document","SplitButton","Window","Pane","Header","HeaderItem","Table","TitleBar","Separator","SemanticZoom","AppBar" };
    static readonly int[] PatProp = { 30031, 30043, 30041, 30036, 30034, 30028, 30040, 30044 };   // Is*PatternAvailable
    static readonly string[] PatName = { "Invoke","Value","Toggle","SelectionItem","Scroll","ExpandCollapse","Text","Window" };
    static string CtName(int id) { int i = id - 50000; return (i >= 0 && i < CT.Length) ? CT[i] : id.ToString(); }
    static bool Has(IUIAutomationElement e, int prop) { try { return (bool)e.GetCurrentPropertyValue(prop); } catch { return false; } }
    static string Pats(IUIAutomationElement e) {
        var l = new List<string>();
        for (int i = 0; i < PatProp.Length; i++) if (Has(e, PatProp[i])) l.Add(PatName[i]);
        return string.Join(",", l.ToArray());
    }
    static string Describe(IUIAutomationElement e) { return CtName(e.CurrentControlType) + " '" + e.CurrentName + "'"; }
    static object Pat(IUIAutomationElement e, int id, string label) {
        object o = null;
        try { o = e.GetCurrentPattern(id); } catch { }
        if (o == null) throw new InvalidOperationException("이 요소는 " + label + " 패턴을 지원하지 않습니다 (" + Describe(e) + " [" + Pats(e) + "])");
        return o;
    }
    static string DoOp(string op, IUIAutomationElement e, string arg, bool flag) {
        string d = Describe(e);
        switch (op) {
            case "invoke": ((IUIAutomationInvokePattern)Pat(e, 10000, "Invoke")).Invoke(); return "invoke 완료: " + d;
            case "set-value": ((IUIAutomationValuePattern)Pat(e, 10002, "Value")).SetValue(arg); return "set-value 완료: " + d + " <- " + arg.Length + "자";
            case "get-value": {
                object o = null; try { o = e.GetCurrentPattern(10002); } catch { }
                if (o != null) return ((IUIAutomationValuePattern)o).CurrentValue;
                try { o = e.GetCurrentPattern(10014); } catch { }
                if (o != null) return ((IUIAutomationTextPattern)o).DocumentRange.GetText(-1);
                return e.CurrentName;
            }
            case "toggle": { var p = (IUIAutomationTogglePattern)Pat(e, 10015, "Toggle"); p.Toggle(); return "toggle 완료: " + d + " 상태=" + p.CurrentToggleState; }
            case "select": ((IUIAutomationSelectionItemPattern)Pat(e, 10010, "SelectionItem")).Select(); return "select 완료: " + d;
            case "expand": { var p = (IUIAutomationExpandCollapsePattern)Pat(e, 10005, "ExpandCollapse"); if (flag) p.Collapse(); else p.Expand(); return "expand/collapse 완료: " + d + " 상태=" + p.CurrentExpandCollapseState; }
            case "scroll": {
                var p = (IUIAutomationScrollPattern)Pat(e, 10004, "Scroll");
                var no = ScrollAmount.ScrollAmount_NoAmount;
                var inc = flag ? ScrollAmount.ScrollAmount_LargeIncrement : ScrollAmount.ScrollAmount_SmallIncrement;
                var dec = flag ? ScrollAmount.ScrollAmount_LargeDecrement : ScrollAmount.ScrollAmount_SmallDecrement;
                switch (arg) { case "down": p.Scroll(no, inc); break; case "up": p.Scroll(no, dec); break; case "right": p.Scroll(inc, no); break; default: p.Scroll(dec, no); break; }
                return "scroll 완료: " + d + string.Format(" 세로 {0:F1}% 가로 {1:F1}%", p.CurrentVerticalScrollPercent, p.CurrentHorizontalScrollPercent);
            }
        }
        throw new ArgumentException(op);
    }
    static bool Inter(string pats) {
        foreach (var p in pats.Split(',')) if (p.Length > 0 && p != "Text" && p != "Window") return true;
        return false;
    }
    public static List<SnapEl> Collect(IntPtr hwnd, int depth, int max, int ox, int oy, out bool truncated) {
        var l = new List<SnapEl>(); bool trunc = false;
        Walk(U().ElementFromHandle(hwnd), 0, depth, max, ox, oy, l, ref trunc);
        truncated = trunc; return l;
    }
    static void Walk(IUIAutomationElement p, int lv, int maxDepth, int max, int ox, int oy, List<SnapEl> l, ref bool trunc) {
        if (lv > maxDepth) return;
        var w = U().ControlViewWalker; var c = w.GetFirstChildElement(p);
        while (c != null) {
            if (l.Count >= max) { trunc = true; return; }
            var s = new SnapEl(); s.Ref = l.Count; s.Depth = lv; s.E = c;
            s.Type = CtName(c.CurrentControlType); s.Name = c.CurrentName ?? ""; s.Id = c.CurrentAutomationId ?? ""; s.Cls = c.CurrentClassName ?? "";
            s.Pats = Pats(c); s.Interactive = Inter(s.Pats);
            try { s.Enabled = c.CurrentIsEnabled != 0; s.Offscreen = c.CurrentIsOffscreen != 0; } catch { s.Enabled = true; s.Offscreen = false; }
            try { var r = c.CurrentBoundingRectangle; s.X = r.left - ox; s.Y = r.top - oy; s.W = r.right - r.left; s.H = r.bottom - r.top; } catch { }
            l.Add(s);
            Walk(c, lv + 1, maxDepth, max, ox, oy, l, ref trunc);
            if (trunc) return;
            c = w.GetNextSiblingElement(c);
        }
    }
    static string Esc(string s) {
        var sb = new StringBuilder();
        foreach (char ch in s) {
            if (ch == '"') sb.Append("\\\""); else if (ch == '\\') sb.Append("\\\\"); else if (ch == '\n') sb.Append("\\n"); else if (ch == '\r') sb.Append("\\r"); else if (ch == '\t') sb.Append("\\t");
            else if (ch < 0x20) sb.AppendFormat("\\u{0:x4}", (int)ch); else sb.Append(ch);
        }
        return sb.ToString();
    }
    public static bool Visible(SnapEl e) { return !e.Offscreen && e.W > 0 && e.H > 0; }
    public static string Json(List<SnapEl> els, bool interactiveOnly, bool visibleOnly) {
        var sb = new StringBuilder("[");
        bool first = true;
        foreach (var e in els) {
            if (interactiveOnly && !e.Interactive) continue;
            if (visibleOnly && !Visible(e)) continue;
            if (!first) sb.Append(","); first = false;
            sb.Append("{\"ref\":").Append(e.Ref).Append(",\"depth\":").Append(e.Depth)
              .Append(",\"type\":\"").Append(e.Type).Append("\",\"name\":\"").Append(Esc(e.Name))
              .Append("\",\"automationId\":\"").Append(Esc(e.Id)).Append("\",\"class\":\"").Append(Esc(e.Cls))
              .Append("\",\"patterns\":\"").Append(e.Pats).Append("\",\"enabled\":").Append(e.Enabled ? "true" : "false")
              .Append(",\"visible\":").Append(Visible(e) ? "true" : "false")
              .Append(",\"rect\":{\"x\":").Append(e.X).Append(",\"y\":").Append(e.Y).Append(",\"w\":").Append(e.W).Append(",\"h\":").Append(e.H)
              .Append("},\"center\":{\"x\":").Append(e.X + e.W / 2).Append(",\"y\":").Append(e.Y + e.H / 2).Append("}}");
        }
        return sb.Append("]").ToString();
    }
    // Set-of-Mark 식 표시: 보이는 상호작용 요소에 ref 번호 상자를 그린다 (좌표계는 Collect 때 준 ox/oy 기준 = window 여야 함)
    public static int Annotate(Bitmap bmp, List<SnapEl> els) {
        int n = 0;
        using (var g = Graphics.FromImage(bmp))
        using (var pen = new Pen(Color.Red, 2))
        using (var font = new Font("Segoe UI", 9, FontStyle.Bold))
        using (var bg = new SolidBrush(Color.Red)) {
            foreach (var e in els) {
                if (!e.Interactive || !Visible(e)) continue;
                g.DrawRectangle(pen, e.X, e.Y, e.W, e.H);
                string t = e.Ref.ToString(); var sz = g.MeasureString(t, font);
                g.FillRectangle(bg, e.X, e.Y, sz.Width, sz.Height);
                g.DrawString(t, font, Brushes.White, e.X, e.Y); n++;
            }
        }
        return n;
    }
    // -Ref 로 지정한 요소에 동작 수행. expectName(와일드카드)을 주면 번호가 밀렸는지 검증한다.
    public static string OpByRef(string op, IntPtr hwnd, int depth, int max, int refNo, string expectName, string arg, bool flag) {
        bool tr; var els = Collect(hwnd, depth, max, 0, 0, out tr);
        if (refNo < 0 || refNo >= els.Count) throw new InvalidOperationException("-Ref " + refNo + " 범위 초과 (요소 " + els.Count + "개). uia-snapshot 을 같은 -Depth/-MaxElements 로 다시 뜨십시오.");
        var s = els[refNo];
        if (!string.IsNullOrEmpty(expectName)) {
            var re = new Regex("^" + Regex.Escape(expectName).Replace("\\*", ".*").Replace("\\?", ".") + "$", RegexOptions.IgnoreCase | RegexOptions.Singleline);
            if (!re.IsMatch(s.Name)) throw new InvalidOperationException("-Ref " + refNo + " 의 이름이 '" + s.Name + "' 라서 -Name '" + expectName + "' 와 다릅니다 (UI 가 바뀌어 번호가 밀렸을 수 있음). 스냅샷을 다시 뜨십시오.");
        }
        return DoOp(op, s.E, arg, flag) + " (ref=" + refNo + ")";
    }
}
"@
}

# ---------------------------------------------------------------- 실행
function Invoke-Action {
    switch -Wildcard ($Action) {
        "monitors" {
            [YrWin2]::Monitors() | ForEach-Object { $f = $_.Split("|"); Write-Output ("모니터 {0}: 가상화면 좌표 x,y,w,h={1} DPI={2} (배율 {3}%) {4} {5}" -f $f[0], $f[1], $f[2], [int]([int]$f[2] * 100 / 96), $f[3], $f[4]) }
            return
        }
        "desktop-*" {
            if ($DesktopName -notlike "Yr*") { Fail "-DesktopName 은 'Yr' 로 시작해야 합니다 (사용자의 Default 데스크톱 보호). 예: -DesktopName YrAgent1" }
            switch ($Action) {
                "desktop-launch" {
                    if (-not $Command) { Fail "-Command (실행할 명령줄) 필요" }
                    $p = [YrDesk]::Launch($DesktopName, $Command)
                    Write-Output "숨은 데스크톱 '$DesktopName' 에서 실행: pid=$p (종료: Stop-Process -Id $p)"
                }
                "desktop-list" { [YrDesk]::Windows($DesktopName) | ForEach-Object { Write-Output $_ } }
                "desktop-screenshot" {
                    if (-not $Out -or -not $Title) { Fail "-Title 과 -Out 필요" }
                    Write-Output ("저장: $Out " + [YrDesk]::CaptureTitle($DesktopName, $Title, $Out))
                }
                "desktop-exec" {
                    # 숨은 데스크톱 안에서 이 스크립트를 다시 실행한다 (UIA/창 메시지는 같은 데스크톱의 프로세스에서만 가능)
                    if (-not $Command) { Fail "-Command (bg_external.ps1 인자, 예: '-Action invoke -Process x -Title y -Name Go') 필요" }
                    $o = Join-Path $env:TEMP ("yr_desktop_exec_{0}.out" -f [guid]::NewGuid().ToString("N"))
                    $cl = 'cmd.exe /c powershell.exe -NoProfile -ExecutionPolicy Bypass -File "{0}" {1} > "{2}" 2>&1' -f $PSCommandPath, $Command, $o
                    $p = [YrDesk]::Launch($DesktopName, $cl)
                    for ($i = 0; $i -lt 60; $i++) { if (-not (Get-Process -Id $p -ErrorAction SilentlyContinue)) { break }; Start-Sleep -Milliseconds 500 }
                    if (Test-Path $o) { Get-Content $o -Encoding Oem; Remove-Item $o -Force }   # cmd 리다이렉트는 OEM 코드페이지로 기록됨
                }
            }
            return
        }
        "cdp-*" {
            $tgt = Get-CdpTarget
            if ($Action -eq "cdp-list") { Write-Output "$($tgt.title) | $($tgt.url)"; return }
            Open-Cdp $tgt.webSocketDebuggerUrl
            try {
                switch ($Action) {
                    "cdp-click" {
                        if ($Selector) { $pt = Get-SelectorCenter $Selector } elseif ($X -ge 0 -and $Y -ge 0) { $pt = @{ x = $X; y = $Y } } else { Fail "-Selector 또는 -X/-Y 필요" }
                        $b = @{ x = [double]$pt.x; y = [double]$pt.y; button = "left"; clickCount = 1 }
                        Call-Cdp "Input.dispatchMouseEvent" ($b + @{ type = "mouseMoved" }) | Out-Null
                        Call-Cdp "Input.dispatchMouseEvent" ($b + @{ type = "mousePressed" }) | Out-Null
                        Call-Cdp "Input.dispatchMouseEvent" ($b + @{ type = "mouseReleased" }) | Out-Null
                        Write-Output ("cdp-click ({0:N0},{1:N0}) 완료" -f $pt.x, $pt.y)
                    }
                    "cdp-type" {
                        if (-not $Text) { Fail "-Text 필요" }
                        if ($Selector) { Call-Cdp "Runtime.evaluate" @{ expression = "document.querySelector($(ConvertTo-Json $Selector -Compress))?.focus()" } | Out-Null }
                        Call-Cdp "Input.insertText" @{ text = $Text } | Out-Null
                        Write-Output "cdp-type: $($Text.Length)자 삽입"
                    }
                    "cdp-key" {
                        if (-not $Key) { Fail "-Key 필요 (Enter, Backspace, Tab, Escape, ArrowDown ...)" }
                        $p = @{ key = $Key; code = $Key }
                        if ($script:vk.ContainsKey($Key)) { $p.windowsVirtualKeyCode = $script:vk[$Key] }
                        if ($Key -eq "Enter") { $p.text = "`r" }
                        Call-Cdp "Input.dispatchKeyEvent" ($p + @{ type = if ($p.text) { "keyDown" } else { "rawKeyDown" } }) | Out-Null
                        Call-Cdp "Input.dispatchKeyEvent" ($p.Clone() + @{ type = "keyUp" }) | Out-Null
                        Write-Output "cdp-key $Key 완료"
                    }
                    "cdp-scroll" {
                        $px = if ($X -ge 0) { $X } else { 100 }; $py = if ($Y -ge 0) { $Y } else { 100 }
                        $dx = 0; $dy = 0
                        switch ($Direction) { "down" { $dy = $Delta } "up" { $dy = -$Delta } "right" { $dx = $Delta } "left" { $dx = -$Delta } }
                        Call-Cdp "Input.dispatchMouseEvent" @{ type = "mouseWheel"; x = [double]$px; y = [double]$py; deltaX = [double]$dx; deltaY = [double]$dy } | Out-Null
                        Write-Output "cdp-scroll $Direction $Delta px 완료"
                    }
                    "cdp-eval" {
                        if (-not $Expression) { Fail "-Expression 필요" }
                        $r = Call-Cdp "Runtime.evaluate" @{ expression = $Expression; returnByValue = $true; awaitPromise = $true }
                        if ($r.exceptionDetails) { Fail "JS 예외: $($r.exceptionDetails.exception.description)" }
                        Write-Output ($r.result.value | ConvertTo-Json -Depth 6 -Compress)
                    }
                    "cdp-screenshot" {
                        if (-not $Out) { Fail "-Out (PNG 경로) 필요" }
                        $r = Call-Cdp "Page.captureScreenshot" @{ format = "png" }
                        [IO.File]::WriteAllBytes($Out, [Convert]::FromBase64String($r.data))
                        Write-Output "저장: $Out ($((Get-Item $Out).Length) bytes)"
                    }
                }
            } finally { $script:ws.Dispose() }
            return
        }
    }

    $top = Get-TargetWindow
    switch ($Action) {
        "list" { Initialize-Uia; Write-Host ([YrUia]::Dump($top, $Depth)) }
        "invoke" { Invoke-UiaOp $top "invoke" }
        "set-value" { Invoke-UiaOp $top "set-value" $Value }
        "get-value" { Invoke-UiaOp $top "get-value" }
        "toggle" { Invoke-UiaOp $top "toggle" }
        "select" { Invoke-UiaOp $top "select" }
        "scroll" { Invoke-UiaOp $top "scroll" $Direction ($Amount -eq "page") }
        "expand" { Invoke-UiaOp $top "expand" "" ([bool]$Collapse) }
        "win-info" { Write-Output ((Get-WindowGeometry $top) | ConvertTo-Json -Depth 5) }
        "win-coords" {
            if (-not $script:BoundXY) { Fail "-X -Y 와 -CoordSpace(window|client|screen) 필요. 예: -X 120 -Y 80 -CoordSpace window  (window=win-capture 스크린샷 좌표)" }
            Write-Output ((Convert-WindowPoint $top $X $Y $CoordSpace) | ConvertTo-Json -Depth 4)
        }
        "uia-snapshot" {
            Initialize-Snap
            $r = [YrWin2]::Rect($top); $co = [YrWin2]::ClientOrigin($top)
            switch ($CoordSpace) { "window" { $ox = $r[0]; $oy = $r[1] } "client" { $ox = $co[0]; $oy = $co[1] } "screen" { $ox = 0; $oy = 0 } }
            $tr = $false
            $els = [YrSnap]::Collect($top, $Depth, $MaxElements, $ox, $oy, [ref]$tr)
            $hdr = (Get-WindowGeometry $top) | ConvertTo-Json -Depth 5 -Compress
            $json = '{"coordSpace":"' + $CoordSpace + '","window":' + $hdr + ',"count":' + $els.Count + ',"truncated":' + $tr.ToString().ToLower() + ',"elements":' + [YrSnap]::Json($els, [bool]$Interactive, [bool]$Interactive) + '}'
            if ($els.Count -eq 0) { Write-Warning "UIA 요소가 0개입니다: 숨김(SW_HIDE) 창이거나 자체 렌더 UI(게임·ImGui)·접근성 비활성 앱일 수 있습니다." }
            if ($Out) { [IO.File]::WriteAllText($Out, $json, (New-Object Text.UTF8Encoding($false))); Write-Output "저장: $Out (요소 $($els.Count)개, truncated=$tr, coordSpace=$CoordSpace)" } else { Write-Output $json }
        }
        "win-capture" {
            if (-not $Out) { Fail "-Out (PNG 경로) 필요" }
            $ok = $false; $nb = 0.0
            $bmp = [YrWin2]::Capture($top, [ref]$ok, [ref]$nb)
            $warn = @()
            if ([YrWin2]::Iconic($top)) { $warn += "최소화된 창: PrintWindow 는 제목 표시줄 크기만 그린다(내용 없음). 내용이 필요하면 창을 복원해야 하며 이는 사용자 화면을 바꾼다." }
            if (-not [YrWin2]::Visible($top)) { $warn += "숨김(SW_HIDE) 창: 내용을 그리지 않는다(검은 화면). UIA 요소도 없다." }
            if ([YrWin2]::Cloaked($top) -gt 0) { $warn += "cloaked=$([YrWin2]::Cloaked($top)): 다른 가상 데스크톱이거나 중단된 UWP 창이다. 내용이 자리표시자일 수 있다." }
            if ($nb -lt 2.0 -and $warn.Count -eq 0) { $warn += "거의 검은 화면(비검정 $([math]::Round($nb,1))%): DirectComposition·GPU 자체 렌더(Vulkan 등) 창일 수 있다. Chromium 은 cdp-screenshot 을 쓴다." }
            $n = 0; $elFile = ""
            if ($Annotate) {
                Initialize-Snap
                $r = [YrWin2]::Rect($top); $tr = $false
                $els = [YrSnap]::Collect($top, $Depth, $MaxElements, $r[0], $r[1], [ref]$tr)   # 항상 window 좌표(스크린샷 기준)
                $n = [YrSnap]::Annotate($bmp, $els)
                $elFile = $Out + ".json"
                [IO.File]::WriteAllText($elFile, ('{"coordSpace":"window","elements":' + [YrSnap]::Json($els, $true, $true) + '}'), (New-Object Text.UTF8Encoding($false)))
            }
            $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png); $w = $bmp.Width; $h = $bmp.Height; $bmp.Dispose()
            $geo = Get-WindowGeometry $top
            Write-Output ([ordered]@{ path = $Out; width = $w; height = $h; coordSpace = "window"; printWindowOk = $ok; nonBlackPct = [math]::Round($nb, 1)
                clientOffsetInWindow = $geo.clientOffsetInWindow; dpi = $geo.dpi; annotated = $n; elementsFile = $elFile; warnings = $warn } | ConvertTo-Json -Depth 4)
        }
        "win-screenshot" {
            if (-not $Out) { Fail "-Out (PNG 경로) 필요" }
            $r = New-Object YrExt+RECT; [YrExt]::GetWindowRect($top, [ref]$r) | Out-Null
            $w = $r.R - $r.L; $h = $r.B - $r.T
            $bmp = New-Object System.Drawing.Bitmap $w, $h
            $g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc()
            $ok = [YrExt]::PrintWindow($top, $hdc, 2)   # PW_RENDERFULLCONTENT: 가려진·백그라운드 창도 캡처
            $g.ReleaseHdc($hdc); $g.Dispose()
            $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
            Write-Output "저장: $Out (${w}x${h}, PrintWindow=$ok)"
        }
        "click-control" {
            $h = Get-TargetControl $top
            $cls = [YrExt]::Cls($h)
            if (($cls -eq "Button" -or $cls -like "*.BUTTON.*") -and $X -lt 0) {   # WinForms 는 클래스명이 WindowsForms10.BUTTON.app... 로 변형됨
                [YrExt]::PostMessage($h, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # BM_CLICK
                Write-Output "BM_CLICK -> 0x$('{0:X}' -f [int64]$h) ($cls)"
            } else {
                $rc = New-Object YrExt+RECT; [YrExt]::GetClientRect($h, [ref]$rc) | Out-Null
                $cx = if ($X -ge 0) { $X } else { [int]($rc.R / 2) }; $cy = if ($Y -ge 0) { $Y } else { [int]($rc.B / 2) }
                $lp = Make-Lparam $cx $cy
                # 포커스 위장 없음: 마우스 메시지만 해당 HWND 큐로 직접 전달
                [YrExt]::PostMessage($h, 0x0200, [IntPtr]::Zero, $lp) | Out-Null          # WM_MOUSEMOVE
                [YrExt]::PostMessage($h, 0x0201, [IntPtr]1, $lp) | Out-Null               # WM_LBUTTONDOWN (MK_LBUTTON)
                [YrExt]::PostMessage($h, 0x0202, [IntPtr]::Zero, $lp) | Out-Null          # WM_LBUTTONUP
                Write-Output "WM_LBUTTON* ($cx,$cy) -> 0x$('{0:X}' -f [int64]$h) ($cls)"
            }
        }
        "send-text" {
            if (-not $Text) { Fail "-Text 필요" }
            $h = Get-TargetControl $top
            if ($Mode -eq "settext") {
                $res = [IntPtr]::Zero
                [YrExt]::SendMessageTimeout($h, 0x000C, [IntPtr]::Zero, $Text, 2, 2000, [ref]$res) | Out-Null   # WM_SETTEXT (SMTO_ABORTIFHUNG)
                Write-Output "WM_SETTEXT $($Text.Length)자 -> 0x$('{0:X}' -f [int64]$h)"
            } elseif ($Mode -eq "imechar") {
                # WM_IME_CHAR(0x286): IME 가 완성한 문자를 보내는 메시지. 한글 완성형 1글자 = 1메시지(조합 과정 없음)
                foreach ($ch in $Text.ToCharArray()) { [YrExt]::PostMessage($h, 0x0286, [IntPtr][int]$ch, [IntPtr]1) | Out-Null }
                Write-Output "WM_IME_CHAR $($Text.Length)자 -> 0x$('{0:X}' -f [int64]$h) ($([YrExt]::Cls($h)))"
            } else {
                foreach ($ch in $Text.ToCharArray()) { [YrExt]::PostMessage($h, 0x0102, [IntPtr][int]$ch, [IntPtr]1) | Out-Null }   # WM_CHAR (UTF-16 코드 유닛)
                Write-Output "WM_CHAR $($Text.Length)자 -> 0x$('{0:X}' -f [int64]$h) ($([YrExt]::Cls($h)))"
            }
        }
        "get-text" { Write-Output ([YrExt]::GetText((Get-TargetControl $top))) }
        "win-scroll" {
            $h = Get-TargetControl $top
            $code = @{ down = 1; up = 0 }[$Direction]   # SB_LINEDOWN=1, SB_LINEUP=0
            if ($Amount -eq "page") { $code = @{ down = 3; up = 2 }[$Direction] }
            if ($null -eq $code) { Fail "win-scroll 은 up/down 만 지원합니다" }
            [YrExt]::PostMessage($h, 0x0115, [IntPtr]$code, [IntPtr]::Zero) | Out-Null   # WM_VSCROLL
            Write-Output "WM_VSCROLL $Direction/$Amount -> 0x$('{0:X}' -f [int64]$h)"
        }
    }
}

function Get-InputState {
    $pt = New-Object YrExt+POINT; [YrExt]::GetCursorPos([ref]$pt) | Out-Null
    [pscustomobject]@{ X = $pt.X; Y = $pt.Y; Fg = [int64][YrExt]::GetForegroundWindow() }
}

if ($Guard) { $before = Get-InputState }
Invoke-Action
if ($Guard) {
    $after = Get-InputState
    $same = ($before.X -eq $after.X) -and ($before.Y -eq $after.Y) -and ($before.Fg -eq $after.Fg)
    Write-Host ("[guard] 커서 {0},{1} -> {2},{3} / 포그라운드 0x{4:X} -> 0x{5:X} : {6}" -f $before.X, $before.Y, $after.X, $after.Y, $before.Fg, $after.Fg, $(if ($same) { "불변" } else { "변경됨!" }))
    if (-not $same) { exit 3 }
}
