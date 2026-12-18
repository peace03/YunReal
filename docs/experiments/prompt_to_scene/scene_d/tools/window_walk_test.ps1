# Path D criterion (b): windowed (not headless) WASD check with the engine's background input path.
# Starts yunreal_player in a window with --bg-input (validation layer on), sends W/D/S/A through
# scripts/bg_input.ps1 (WM_APP key messages: the user's real keyboard/mouse/focus are not used),
# grabs window captures with scripts/bg_external.ps1 win-capture, then closes the player with Esc.
# The walker script logs "walk t=.. keys=.. pos=x,y,z" every 0.5 s while a key is held.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/window_walk_test.ps1 [-Scene walktest_window_d2.yun.scene.json -OutName window_walk_d2] [-MinWaitSec 25] [-Dir <scene folder, repo-relative>]
param([string]$Scene = "walktest_window.yun.scene.json", [string]$OutName = "window_walk", [int]$MinWaitSec = 12,
      [string]$Dir = "docs/experiments/prompt_to_scene/scene_d")
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..\..")).Path
. (Join-Path $repo "scripts\vulkan_env.ps1") | Out-Null
Set-Location $repo
$D = $Dir
$out = Join-Path $repo "$D/out/$OutName"
New-Item -ItemType Directory -Force $out | Out-Null
$exe = Join-Path $repo "build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe"
$p = Start-Process -FilePath $exe -PassThru -WorkingDirectory $repo `
    -ArgumentList @("--scene", "$D/$Scene", "--bg-input", "--width", "1280", "--height", "720") `
    -RedirectStandardOutput "$out/player_stdout.log" -RedirectStandardError "$out/player_stderr.log"
$bg = Join-Path $repo "scripts\bg_input.ps1"
$cap = Join-Path $repo "scripts\bg_external.ps1"
function Send-Key([string]$k, [int]$ms) {
    & powershell -ExecutionPolicy Bypass -File $bg -Action key -Process yunreal_player -Key $k -HoldMs $ms | Out-Null
    Start-Sleep -Milliseconds 400
}
function Save-Shot([string]$name) {
    $t = (Get-Process -Id $p.Id).MainWindowTitle
    & powershell -ExecutionPolicy Bypass -File $cap -Action win-capture -Process yunreal_player -Title $t -Out "$out/$name.png" | Select-Object -First 1 | Write-Host
}
# wait for the window and the first frames (scene + foliage scatter + shader cache)
for ($i = 0; $i -lt 60; $i++) {
    Start-Sleep -Seconds 1
    $w = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if ($w -and $w.MainWindowHandle -ne 0 -and $i -ge $MinWaitSec) { break }
}
Start-Sleep -Seconds 3
Save-Shot "0_start"
Send-Key "w" 3000; Save-Shot "1_after_w"
Send-Key "d" 1500; Save-Shot "2_after_d"
Send-Key "s" 1500; Save-Shot "3_after_s"
Send-Key "a" 1500; Save-Shot "4_after_a"
Send-Key "e" 1000; Send-Key "w" 2500; Save-Shot "5_turn_e_then_w"
Send-Key "escape" 200
Start-Sleep -Seconds 3
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force; Write-Host "player killed (did not exit on Esc)" }
Write-Host "exit code: $($p.ExitCode)"
Select-String -Path "$out/player_stdout.log", "$out/player_stderr.log" -Pattern "walk |Validation|VUID|validation" | ForEach-Object { $_.Line }
