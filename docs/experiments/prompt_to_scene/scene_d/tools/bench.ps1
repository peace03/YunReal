# Path D criterion (c): 1920x1080 frame time from the player start view (same method as scripts/bench_sponza.ps1
# and paths A-C): release, headless, --no-validation, wall clock of 960 frames minus 60 frames, divided by 900.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/bench.ps1 [-Runs 2] [-Scene forest_cabin_d2.yun.scene.json]
param([int]$Runs = 2, [string]$Scene = "forest_cabin_d.yun.scene.json")
$ErrorActionPreference = "Continue"  # the player logs to stderr; PS 5.1 would turn that into an error
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..\..")).Path
. (Join-Path $repo "scripts\vulkan_env.ps1") | Out-Null
Set-Location $repo
$exe = Join-Path $repo "build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe"
$scene = "docs/experiments/prompt_to_scene/scene_d/$Scene"
function Measure-Run([int]$n) {
    $out = Join-Path $env:TEMP "yr_bench_scene_d"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $line = (& $exe --scene $scene --headless --frames $n --width 1920 --height 1080 --no-validation --out $out 2>$null |
        Select-String '"ok"').Line
    $sw.Stop()
    if (-not $line) { throw "player run failed ($n frames)" }
    $j = $line | ConvertFrom-Json
    [pscustomobject]@{ wall_ms = $sw.Elapsed.TotalMilliseconds; gpu_ms = $j.avg_gpu_ms }
}
for ($r = 1; $r -le $Runs; $r++) {
    $short = Measure-Run 60
    $long = Measure-Run 960
    $per = ($long.wall_ms - $short.wall_ms) / 900
    "run {0}: frame {1:N2} ms ({2:N0} FPS), GPU avg {3:N2} ms (60f wall {4:N0} ms, 960f wall {5:N0} ms)" -f $r, $per, (1000 / $per), $long.gpu_ms, $short.wall_ms, $long.wall_ms
}
