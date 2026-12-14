# Path D: every model goes through the engine's own importer (yunreal_cli asset import).
# No Python post-processing: card thinning, simplification, wind vertex colours, alpha-map merge,
# BLEND->MASK, UV tangents and KHR_texture_transform are all done by the engine (main 7668fc1).
# Run from the repo root:  powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/import_assets.ps1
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
}

$leaf = @("--auto-alpha-maps", "--alpha-cutoff", "0.4", "--vertex-colors", "wind_plant")
$twig = @("--auto-alpha-maps", "--alpha-cutoff", "0.45", "--vertex-colors", "wind_tree")

# C scans (Poly Haven, CC0)
Import-Model "_dl/fern_02/fern_02_2k.gltf" "fern_a" (@("--node", "fern_02_a") + $leaf)
Import-Model "_dl/fern_02/fern_02_2k.gltf" "fern_b" (@("--node", "fern_02_b") + $leaf)
Import-Model "_dl/fern_02/fern_02_2k.gltf" "fern_c" (@("--node", "fern_02_c") + $leaf)
Import-Model "_dl/nettle_plant/nettle_plant_2k.gltf" "nettle_tall" (@("--node", "nettle_plant_tall_a_LOD0") + $leaf)
Import-Model "_dl/nettle_plant/nettle_plant_2k.gltf" "nettle_med" (@("--node", "nettle_plant_medium_b_LOD0") + $leaf)
Import-Model "_dl/nettle_plant/nettle_plant_2k.gltf" "nettle_small" (@("--node", "nettle_plant_small_a_LOD0") + $leaf)
Import-Model "_dl/shrub_01/shrub_01_2k.gltf" "shrub01" (@("--card-keep", "0.35", "--card-seed", "5") + $leaf)
Import-Model "_dl/shrub_04/shrub_04_2k.gltf" "shrub04" $leaf
foreach ($i in 1, 3, 5) { Import-Model "_dl/rock_moss_set_01/rock_moss_set_01_1k.gltf" "rock$i" @("--node", "rock_moss_set_01_rock0$i") }
Import-Model "_dl/tree_stump_01/tree_stump_01_1k.gltf" "stump" @()
Import-Model "_dl/dead_tree_trunk/dead_tree_trunk_1k.gltf" "log" @()
foreach ($v in "b", "c") {
    Import-Model "_dl/fir_tree_01/fir_tree_01_2k.gltf" "fir_$v" (@("--node", "fir_tree_01_${v}_LOD0", "--card-count", "42000", "--card-seed", "11") + $twig)
    Import-Model "_dl/fir_tree_01/fir_tree_01_2k.gltf" "fir_${v}_lod1" (@("--node", "fir_tree_01_${v}_LOD0", "--card-count", "7500", "--card-seed", "11",
        "--simplify", "0.1", "--exclude-material", "fir_tree_01_dead_branches") + $twig)
}
# B card vegetation (scene_b/tools/veg_gen.py output; the engine has no vegetation generator) is already
# engine-ready (MASK, wind COLOR_0) and is referenced directly from scene_b/meshes by the scene.
