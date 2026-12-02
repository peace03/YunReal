[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("click", "doubleclick", "drag", "scroll", "key", "keys", "info", "type")]
    [string]$Action,
    # 대상 프로세스 이름 (확장자 제외): yunreal_editor, yunreal_player, YunRealArena ...
    [Parameter(Mandatory = $true)]
    [string]$Process,
    # click: 좌표. 기본은 창 클라이언트 좌표 (제목 표시줄·테두리를 뺀 영역 기준; -Action info로 오프셋 확인)
    # -CoordSpace 로 스크린샷/창 좌표를 주면 스크립트가 클라이언트 좌표로 자동 변환한다.
    [int]$X = 0,
    [int]$Y = 0,
    # client(기본) = SDL 클라이언트 좌표(DPI 독립 포인트, 앱이 받는 값 그대로)
    # screenshot  = 창 전체(제목 표시줄 포함) 캡처 이미지의 픽셀 좌표 (물리 픽셀, DPI 배율 포함)
    # window      = 창 사각형(GetWindowRect) 왼쪽 위에서 잰 DPI 독립 포인트
    [ValidateSet("client", "screenshot", "window")]
    [string]$CoordSpace = "client",
    # screenshot 이 축소된 이미지일 때 그 이미지의 가로 픽셀 수 (0 = 축소 없음, 1:1)
    [int]$ShotWidth = 0,
    [ValidateSet("left", "right", "middle")]
    [string]$Button = "left",
    # key/keys: 키 이름 (w a s d up down left right space esc enter tab backspace 0-9 a-z)
    [string]$Key = "",
    [string[]]$Keys = @(),
    # key/keys: 누르고 있는 시간(ms)
    [int]$HoldMs = 120,
    # drag: 끝 좌표(시작은 -X/-Y). -Steps 개로 보간한 경로를 -StepMs 간격으로 보낸다.
    [int]$ToX = 0,
    [int]$ToY = 0,
    [int]$Steps = 10,
    [int]$StepMs = 40,
    # scroll: 노치 수(양수 = 위/앞으로, 음수 = 아래). -Horizontal 이면 가로 휠.
    [int]$Notches = 0,
    [switch]$Horizontal,
    # click/doubleclick/drag/scroll/key/keys 에 적용할 수정키: ctrl,shift,alt
    [string[]]$Modifiers = @(),
    # type: 확정된 유니코드 텍스트(한글 포함)를 포커스된 입력창에 넣는다. IME 조합 상태는 없다.
    [string]$Text = ""
)

# 사용자의 마우스·키보드·창 포커스를 건드리지 않고 YunReal 앱(에디터·플레이어)에 입력을 보낸다.
#
# 대상 앱은 --bg-input 으로 실행했거나 환경 변수 YR_BG_INPUT=1 이어야 한다
# (scripts/run.ps1 -BgInput 이 이를 대신 해 준다).
#
# 왜 일반 WM_MOUSEMOVE/WM_KEYDOWN이 아닌가: SDL3 + Dear ImGui는 앱이 포커스를 가졌다고 믿는 동안
# 매 프레임 "실제" 커서 위치를 전역 상태로 읽어 ImGui 마우스 위치를 덮어쓴다. 그래서 PostMessage로
# 보낸 이동이 무시되고 클릭이 엉뚱한 곳에 들어간다(실측). 대신 앱이 이해하는 전용 창 메시지
# (WM_APP+0x11 마우스 상태, WM_APP+0x12 키)를 보내고, 앱이 SDL 훅에서 가로채 ImGui·스크립트에 직접
# 전달한다. 실제 입력 장치와 OS 포커스는 전혀 쓰지 않는다.
#   powershell -ExecutionPolicy Bypass -File scripts/bg_input.ps1 -Action click -Process yunreal_editor -X 315 -Y 578
#   powershell -ExecutionPolicy Bypass -File scripts/bg_input.ps1 -Action key   -Process YunRealArena -Key w -HoldMs 800
#   드래그(보간 10스텝):  -Action drag -Process yunreal_editor -X 900 -Y 200 -ToX 960 -ToY 200 -Steps 12
#   휠 스크롤(아래 3노치): -Action scroll -Process yunreal_editor -X 100 -Y 300 -Notches -3
#   스크린샷 좌표로 클릭: -Action click -Process yunreal_editor -CoordSpace screenshot -X 323 -Y 609  (자동 변환; 축소 이미지면 -ShotWidth)
#   더블클릭:             -Action doubleclick -Process yunreal_editor -X 100 -Y 300
#   Shift+클릭 / Ctrl+드래그: -Action click ... -Modifiers shift   /   -Action drag ... -Modifiers ctrl
#   Ctrl+A:               -Action keys -Process yunreal_editor -Keys ctrl,a
#   (keys 에서 ctrl/shift/alt 는 수정키로 먼저 눌리고 나중에 떼진다. 위 메시지 규약은 05-ai-bridge-and-mcp.md §6)
$ErrorActionPreference = "Stop"
# bash 등에서 "-Keys ctrl,a" 가 한 문자열로 와도 쉼표로 나눈다.
$Keys = @($Keys | ForEach-Object { $_ -split "," } | Where-Object { $_ })
$Modifiers = @($Modifiers | ForEach-Object { $_ -split "," } | Where-Object { $_ })

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class YrWin {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll", SetLastError = true)] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr ctx);
}
"@

$WM_YR_MOUSE = 0x8000 + 0x11   # wParam = 버튼 비트(1 왼쪽, 2 오른쪽), lParam = x | y << 16
$WM_YR_KEY = 0x8000 + 0x12     # wParam = 가상 키 코드, lParam = 1 누름 / 0 뗌
$WM_YR_WHEEL = 0x8000 + 0x13   # wParam = 휠 델타 i16 (노치 x 120, 양수 = 위), lParam bit0 = 가로

$WM_YR_TEXT = 0x8000 + 0x14    # wParam = UTF-32 코드포인트 하나 (순서대로 전송, 서로게이트는 합쳐서 보냄)

# PowerShell 은 기본이 DPI 비인식이라 GetWindowRect 등이 가상화된(배율 적용 전) 값을 돌려준다.
# 스크린샷은 물리 픽셀이므로 Per-Monitor V2(-4)로 올려 물리 픽셀 좌표를 얻는다
# (trycua/cua 의 Windows 드라이버, Windows-MCP 도 같은 이유로 PMv2 를 선언한다).
try { [void][YrWin]::SetProcessDpiAwarenessContext([IntPtr]::new(-4)) } catch { }

$proc = Get-Process -Name $Process -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $proc) { throw "'$Process' 프로세스의 창을 찾지 못했습니다." }
$hwnd = $proc.MainWindowHandle

function Send([uint32]$msg, [int64]$w, [int64]$l) {
    if (-not [YrWin]::PostMessageW($hwnd, $msg, [IntPtr]$w, [IntPtr]$l)) {
        throw "PostMessage 실패 (msg=0x{0:X})" -f $msg
    }
}
# 창 기하: 모두 물리 픽셀. offX/offY = 클라이언트 원점이 창 사각형 왼쪽 위에서 떨어진 거리.
function Geometry {
    $client = New-Object YrWin+RECT; $win = New-Object YrWin+RECT; $pt = New-Object YrWin+POINT
    [void][YrWin]::GetClientRect($hwnd, [ref]$client); [void][YrWin]::GetWindowRect($hwnd, [ref]$win)
    [void][YrWin]::ClientToScreen($hwnd, [ref]$pt)
    $dpi = [YrWin]::GetDpiForWindow($hwnd); if ($dpi -eq 0) { $dpi = 96 }
    [pscustomobject]@{
        ClientW = $client.Right; ClientH = $client.Bottom; WinW = $win.Right - $win.Left; WinH = $win.Bottom - $win.Top
        OffX = $pt.X - $win.Left; OffY = $pt.Y - $win.Top; Dpi = $dpi; Scale = $dpi / 96.0
    }
}
# 입력 좌표 -> 앱이 받는 클라이언트 좌표(포인트). 변환식은 -Action info 가 출력한다.
#   screenshot: client = (shot * (WinW / ShotWidth) - Off) / Scale    (ShotWidth 0 이면 배율 1)
#   window    : client = win - Off / Scale
function ToClient([int]$x, [int]$y) {
    if ($CoordSpace -eq "client") { return @($x, $y) }
    $g = Geometry
    if ($CoordSpace -eq "screenshot") {
        $k = if ($ShotWidth -gt 0) { $g.WinW / $ShotWidth } else { 1.0 }
        return @([int][Math]::Round(($x * $k - $g.OffX) / $g.Scale), [int][Math]::Round(($y * $k - $g.OffY) / $g.Scale))
    }
    @([int][Math]::Round($x - $g.OffX / $g.Scale), [int][Math]::Round($y - $g.OffY / $g.Scale))
}
if ($Action -in @("click", "doubleclick", "drag", "scroll")) {
    $X, $Y = ToClient $X $Y
    if ($Action -eq "drag") { $ToX, $ToY = ToClient $ToX $ToY }
}

function MouseState([int]$buttons, [int]$x, [int]$y) {
    Send $WM_YR_MOUSE $buttons ([int64]((($y -band 0xFFFF) -shl 16) -bor ($x -band 0xFFFF)))
}

$vk = @{
    "left" = 0x25; "up" = 0x26; "right" = 0x27; "down" = 0x28; "space" = 0x20; "esc" = 0x1B; "escape" = 0x1B
    "enter" = 0x0D; "return" = 0x0D; "tab" = 0x09; "backspace" = 0x08; "delete" = 0x2E
    "ctrl" = 0x11; "control" = 0x11; "shift" = 0x10; "alt" = 0x12
    "home" = 0x24; "end" = 0x23; "pageup" = 0x21; "pagedown" = 0x22; "insert" = 0x2D
}
foreach ($i in 1..12) { $vk["f$i"] = 0x70 + $i - 1 }
foreach ($c in [char[]]"abcdefghijklmnopqrstuvwxyz") { $vk["$c"] = [int][char]::ToUpper($c) }
foreach ($c in [char[]]"0123456789") { $vk["$c"] = [int]$c }

$modKeys = @("ctrl", "control", "shift", "alt")
function ModVk([string[]]$names) {
    $names | ForEach-Object {
        if (-not $vk.ContainsKey($_.ToLower())) { throw "알 수 없는 수정키: $_" }
        $vk[$_.ToLower()]
    }
}
# 수정키를 먼저 누르고(ImGui가 한 프레임 보게 잠시 대기) 작업 후 뗀다.
function WithModifiers([string[]]$mods, [scriptblock]$body) {
    $codes = @(ModVk $mods)
    foreach ($c in $codes) { Send $WM_YR_KEY $c 1 }
    if ($codes.Count -gt 0) { Start-Sleep -Milliseconds 120 }
    try { & $body } finally {
        foreach ($c in $codes) { try { Send $WM_YR_KEY $c 0 } catch { } }
    }
}

function PressKeys([string[]]$names, [int]$holdMs) {
    $mods = @($names | Where-Object { $modKeys -contains $_.ToLower() })
    $plain = @($names | Where-Object { $modKeys -notcontains $_.ToLower() })
    foreach ($n in $plain) { if (-not $vk.ContainsKey($n.ToLower())) { throw "알 수 없는 키: $n" } }
    WithModifiers ($mods + $Modifiers) {
        foreach ($n in $plain) { Send $WM_YR_KEY $vk[$n.ToLower()] 1 }
        Start-Sleep -Milliseconds $holdMs
        # Esc 등으로 앱이 이미 종료됐다면 키 뗌 전달은 실패해도 정상이다.
        foreach ($n in $plain) { try { Send $WM_YR_KEY $vk[$n.ToLower()] 0 } catch { } }
    }
}
function ButtonBit { switch ($Button) { "left" { 1 } "right" { 2 } "middle" { 4 } } }
function ClickOnce([int]$b, [int]$x, [int]$y) {
    MouseState $b $x $y
    Start-Sleep -Milliseconds $HoldMs
    MouseState 0 $x $y
}

# PowerShell 5.1 문자열은 UTF-16: 서로게이트 쌍을 하나의 코드포인트로 합쳐 순서대로 보낸다.
function TypeText([string]$text) {
    $i = 0
    while ($i -lt $text.Length) {
        $cp = [char]::ConvertToUtf32($text, $i)   # 짝이 안 맞는 서로게이트는 예외 -> 잘못된 입력 거부
        $i += if ([char]::IsHighSurrogate($text[$i])) { 2 } else { 1 }
        Send $WM_YR_TEXT $cp 0
    }
}

switch ($Action) {
    "info" {
        $g = Geometry
        "hwnd=0x{0:X} title='{1}' client={2}x{3}px client_origin_in_window=({4},{5})px dpi={6} scale={7:N2}" -f $hwnd.ToInt64(),
            $proc.MainWindowTitle, $g.ClientW, $g.ClientH, $g.OffX, $g.OffY, $g.Dpi, $g.Scale
        "window={0}x{1}px client_points={2}x{3}" -f $g.WinW, $g.WinH, [Math]::Round($g.ClientW / $g.Scale), [Math]::Round($g.ClientH / $g.Scale)
        "-CoordSpace screenshot: client = (shot * (window_px / ShotWidth) - ({0},{1})) / {2:N2}   (ShotWidth 생략 시 배율 1)" -f $g.OffX, $g.OffY, $g.Scale
        "-CoordSpace window    : client = window - ({0:N1},{1:N1})" -f ($g.OffX / $g.Scale), ($g.OffY / $g.Scale)
        "-CoordSpace client    : 변환 없음 (기본)"
    }
    "click" {
        # ImGui는 호버를 한 프레임 먼저 봐야 클릭을 버튼에 넘긴다: 이동 -> 잠시 대기 -> 누름 -> 뗌.
        WithModifiers $Modifiers {
            MouseState 0 $X $Y
            Start-Sleep -Milliseconds 120
            ClickOnce (ButtonBit) $X $Y
        }
    }
    "doubleclick" {
        # ImGui 더블클릭 판정(MouseDoubleClickTime 0.30 s)보다 짧게: 클릭 간격 = HoldMs 두 번.
        WithModifiers $Modifiers {
            MouseState 0 $X $Y
            Start-Sleep -Milliseconds 120
            $b = ButtonBit
            ClickOnce $b $X $Y
            Start-Sleep -Milliseconds ([Math]::Min($HoldMs, 60))
            ClickOnce $b $X $Y
        }
    }
    "drag" {
        # 시작점 호버 -> 누름 -> 보간 경로 이동(-Steps 개, 각 -StepMs) -> 끝점에서 뗌.
        # 앱은 샘플을 합치지 않고 프레임당 하나씩 재생하므로 느린 프레임에서도 경로가 유지된다.
        if ($Steps -lt 1) { throw "-Steps는 1 이상이어야 합니다." }
        WithModifiers $Modifiers {
            $b = ButtonBit
            MouseState 0 $X $Y
            Start-Sleep -Milliseconds 120
            MouseState $b $X $Y
            Start-Sleep -Milliseconds 120
            for ($i = 1; $i -le $Steps; $i++) {
                $px = [int][Math]::Round($X + ($ToX - $X) * $i / $Steps)
                $py = [int][Math]::Round($Y + ($ToY - $Y) * $i / $Steps)
                MouseState $b $px $py
                Start-Sleep -Milliseconds $StepMs
            }
            Start-Sleep -Milliseconds 80
            MouseState 0 $ToX $ToY
        }
    }
    "scroll" {
        if ($Notches -eq 0) { throw "-Notches(0이 아닌 정수)가 필요합니다." }
        WithModifiers $Modifiers {
            MouseState 0 $X $Y
            Start-Sleep -Milliseconds 120
            $dir = [Math]::Sign($Notches)
            for ($i = 0; $i -lt [Math]::Abs($Notches); $i++) {
                $delta = ($dir * 120) -band 0xFFFF
                Send $WM_YR_WHEEL $delta ([int]$Horizontal.IsPresent)
                Start-Sleep -Milliseconds $StepMs
            }
        }
    }
    "key" {
        if (-not $Key) { throw "-Key가 필요합니다." }
        PressKeys @($Key) $HoldMs
    }
    "keys" {
        if ($Keys.Count -eq 0) { throw "-Keys가 필요합니다." }
        PressKeys $Keys $HoldMs
    }
    "type" {
        if (-not $Text) { throw "-Text가 필요합니다." }
        TypeText $Text
    }
}
