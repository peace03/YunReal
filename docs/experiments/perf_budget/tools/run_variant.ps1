# Bench (base/variant alternating, -Runs) + FLIP capture/compare of one variant made by make_variant.py.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/perf_budget/tools/run_variant.ps1 -Name <name> [-Runs 3] [-NoBench] [-NoFlip]
param([string]$Name, [int]$Runs = 3, [switch]$NoBench, [switch]$NoFlip)
$ErrorActionPreference = "Continue"
Set-Location (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\.."))
. .\scripts\vulkan_env.ps1 | Out-Null
$S = "docs/experiments/prompt_to_scene/scene_d/forest_cabin_d5.yun.scene.json"
$P = "docs/experiments/perf_budget/steps"
$run = "docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py"
if (-not $NoFlip) {
    foreach ($c in "cap_$Name", "cmp_$Name") {
        python -P $run "$P/$c.json" --scene $S --log "docs/experiments/perf_budget/out/$c.log" --max-chars 400 --no-validation 2>&1 |
            Select-String "compare_golden|error|fail"
    }
}
if (-not $NoBench) {
    python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py "$P/bench_$Name.json" --runs $Runs 2>&1 |
        Select-String "^run|^==|foliage|csm_|deferred|terrain_g|pbr_gbuffer"
}
