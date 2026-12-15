# Recreates the prototype shader trees the bench configs run from (variant "cwd": the player finds
# shaders/ and shaders/rdg/ upward from its working directory). Measurement only, under out/ (git-ignored):
#   out/sr1024, out/sr1536: default_pbr.yun.rdg.json with 1024 / 1536 shadow cascades (approach A prototype)
#   out/pc: impostor shadow casters sample one atlas cell (approach C prototype, steps/proto_c_*.patch)
#   out/sp: sr1024 + pc
#   powershell -ExecutionPolicy Bypass -File docs/experiments/perf_budget/tools/make_proto_trees.ps1
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
Set-Location $repo
$out = "docs/experiments/perf_budget/out"
function New-Tree([string]$name, [int]$res, [bool]$pc) {
    $dst = "$out/$name"
    if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
    New-Item -ItemType Directory -Force $dst | Out-Null
    Copy-Item -Recurse shaders (Join-Path $dst "shaders")
    if ($res -gt 0) {
        $j = Join-Path $dst "shaders/rdg/default_pbr.yun.rdg.json"
        $t = [IO.File]::ReadAllText($j) -replace '"fixed_width": 2048', "`"fixed_width`": $res" -replace '"fixed_height": 2048', "`"fixed_height`": $res"
        [IO.File]::WriteAllText($j, $t)
    }
    if ($pc) {
        git apply --directory="$dst" docs/experiments/perf_budget/steps/proto_c_impostor_shadow_one_cell.patch
        if ($LASTEXITCODE -ne 0) { throw "patch failed for $name" }
    }
}
New-Tree "sr1024" 1024 $false
New-Tree "sr1536" 1536 $false
New-Tree "pc" 0 $true
New-Tree "sp" 1024 $true
