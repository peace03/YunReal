[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet(
        "list", "invoke", "set-value", "get-value", "toggle", "select", "scroll", "expand", "win-screenshot",
        "click-control", "send-text", "get-text", "win-scroll",
        "desktop-launch", "desktop-exec", "desktop-list", "desktop-screenshot",
        "cdp-list", "cdp-click", "cdp-type", "cdp-key", "cdp-scroll", "cdp-eval", "cdp-screenshot")]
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
    [ValidateSet("wmchar", "settext")]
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
    Initialize-Uia
    try { Write-Output ([YrUia]::Op($op, $hwnd, $Name, $AutomationId, $ControlType, $Index, $arg, $flag)) }
    catch { Fail ($_.Exception.GetBaseException().Message) }
}

# ---------------------------------------------------------------- Win32 자식 컨트롤
function Get-TargetControl([IntPtr]$top) {
    if (-not $ClassName -and -not $Text) { return $top }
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

# ---------------------------------------------------------------- 실행
function Invoke-Action {
    switch -Wildcard ($Action) {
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
            if ($cls -eq "Button" -and $X -lt 0) {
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
