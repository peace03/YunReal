# Phase B2 PSO cache A/B: first-frame pipeline creation of a scene under four cache states, rounds alternate.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/phase_b2/tools/pso_cache_ab.ps1 [-Rounds 3] [-Scene <scene>] [-Tag d12]
# cold_*  : the player copied to a new folder per run (the NVIDIA driver shader cache is per executable path)
# *_off   : YR_PIPELINE_CACHE_DIR=off; *_app : the app pipeline cache warmed by a previous run
param([int]$Rounds = 3, [string]$Scene = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d12.yun.scene.json", [string]$Tag = "d12")
$ErrorActionPreference = "Continue"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
Set-Location $repo
. .\scripts\vulkan_env.ps1 | Out-Null
$out = "docs/experiments/phase_b2/out/pso_ab"
New-Item -ItemType Directory -Force $out | Out-Null
$exeDir = "build\windows-msvc-release\apps\yunreal_player"
$appCache = Join-Path $repo "build\b2tmp\pso_app_$Tag"
# Warm the app cache once (and the driver cache of the normal exe path).
python -P docs/experiments/phase_b2/tools/b2_run.py --scene $Scene --out "$out/${Tag}_seed.json" --env "YR_PIPELINE_CACHE_DIR=$appCache" --first 3 --frames 0
for ($r = 1; $r -le $Rounds; $r++) {
    foreach ($cond in "cold_off", "cold_app", "drv_off", "warm") {
        $exe = "$exeDir\yunreal_player.exe"
        $tmp = $null
        if ($cond -like "cold_*") {
            $tmp = Join-Path $repo ("build\b2tmp\cold_" + [guid]::NewGuid().ToString("N").Substring(0, 8))
            New-Item -ItemType Directory -Force $tmp | Out-Null
            Copy-Item "$exeDir\yunreal_player.exe", "$exeDir\slang.dll" $tmp
            $exe = "$tmp\yunreal_player.exe"
        }
        $pc = if ($cond -like "*_off") { "off" } else { $appCache }
        python -P docs/experiments/phase_b2/tools/b2_run.py --scene $Scene --exe $exe --out "$out/${Tag}_${cond}_r$r.json" --env "YR_PIPELINE_CACHE_DIR=$pc" --first 30 --frames 0
        if ($tmp) { Remove-Item -Recurse -Force $tmp }
    }
}
