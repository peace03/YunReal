# Path D4 (alternative 2: more CC0 scans): imports the assets of assets_d4.urls.txt with the engine's own
# importer only (yunreal_cli asset import), the same way as import_assets.ps1. No Python post-processing.
# Run from the repo root after fetch_assets.ps1 -List assets_d4.urls.txt:
#   powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/import_assets_d4.ps1
$ErrorActionPreference = "Stop"
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..\..")
. (Join-Path $repo "scripts\vulkan_env.ps1") | Out-Null
$cli = Join-Path $repo "build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe"
Set-Location (Join-Path $PSScriptRoot "..")

function Import-Model([string]$src, [string]$name, [string[]]$opts) {
    if (Test-Path "assets/$name/$name.yun.prefab.json") { Write-Host "skip $name (exists)"; return }
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $out = & $cli asset import $src --out "assets/$name" --name $name --no-collider @opts
    if ($LASTEXITCODE -ne 0) { throw "import $name failed: $out" }
    $r = Get-Content "assets/$name/import_report.json" -Raw | ConvertFrom-Json
    Write-Host ("{0,-14} tris {1,8} -> {2,8}  cards {3,6} -> {4,6}  alpha {5} mask {6}  warn {7}  {8:n1}s" -f $name,
        $r.triangle_count, $r.processed_triangle_count, $r.cards_before, $r.cards_after, $r.alpha_maps_merged,
        $r.materials_made_mask, @($r.warnings).Count, $sw.Elapsed.TotalSeconds)
    foreach ($w in @($r.warnings)) { if ($w) { Write-Host "  warn: $w" } }
}

$leaf = @("--auto-alpha-maps", "--alpha-cutoff", "0.4", "--vertex-colors", "wind_plant")
$twig = @("--auto-alpha-maps", "--alpha-cutoff", "0.45", "--vertex-colors", "wind_tree")

# Conifers: Poly Haven Pine Tree 01 (tall, layered crown) and Fir Sapling Medium (young understory conifers)
Import-Model "_dl/pine_tree_01/pine_tree_01_2k.gltf" "pine_b" (@("--node", "pine_tree_01_b_LOD0", "--card-count", "20000", "--card-seed", "11",
    "--exclude-material", "pine_tree_01_dead_branches") + $twig)
Import-Model "_dl/pine_tree_01/pine_tree_01_2k.gltf" "pine_b_lod1" (@("--node", "pine_tree_01_b_LOD0", "--card-count", "4000", "--card-seed", "11",
    "--simplify", "0.1", "--exclude-material", "pine_tree_01_dead_branches") + $twig)
Import-Model "_dl/fir_sapling_medium/fir_sapling_medium_2k.gltf" "sapling_b" (@("--node", "fir_sapling_medium_b_LOD0", "--card-count", "16000", "--card-seed", "3") + $twig)
Import-Model "_dl/fir_sapling_medium/fir_sapling_medium_2k.gltf" "sapling_b_lod1" (@("--node", "fir_sapling_medium_b_LOD0", "--card-count", "3500", "--card-seed", "3",
    "--simplify", "0.15", "--exclude-material", "fir_sapling_medium_branches_dead") + $twig)
# Broadleaf shrubs without flowers (replace shrub_01, whose white flower clusters showed as white dots)
Import-Model "_dl/shrub_02/shrub_02_2k.gltf" "shrub02" $leaf
Import-Model "_dl/shrub_03/shrub_03_2k.gltf" "shrub03" $leaf
# Forest floor and props
Import-Model "_dl/moss_01/moss_01_2k.gltf" "moss" @("--auto-alpha-maps", "--alpha-cutoff", "0.4", "--vertex-colors", "drop")
Import-Model "_dl/tree_stump_02/tree_stump_02_1k.gltf" "stump2" @()
Import-Model "_dl/dead_tree_trunk_02/dead_tree_trunk_02_1k.gltf" "log2" @()
foreach ($i in "07", "10") { Import-Model "_dl/rock_moss_set_02/rock_moss_set_02_1k.gltf" "rock2_$i" @("--node", "rock_moss_set_02_rock$i") }
Import-Model "_dl/dry_branches_medium_01/dry_branches_medium_01_1k.gltf" "branches" @()
Import-Model "_dl/root_cluster_01/root_cluster_01_1k.gltf" "roots" @("--simplify", "0.3")
Import-Model "_dl/wooden_crate_01/wooden_crate_01_1k.gltf" "crate" @()
Import-Model "_dl/wooden_bucket_01/wooden_bucket_01_1k.gltf" "bucket" @()
