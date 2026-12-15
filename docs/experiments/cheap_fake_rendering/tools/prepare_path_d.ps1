# Rebuilds the path D (D5) scene inputs exactly as LOG_D4/LOG_D5 "파이프라인" (assets already fetched with
# scene_d/tools/fetch_assets.ps1 both lists, scene_b cards generated). Run from the repo root.
$ErrorActionPreference = "Continue"
$D = "docs/experiments/prompt_to_scene/scene_d"
. .\scripts\vulkan_env.ps1 | Out-Null
powershell -ExecutionPolicy Bypass -File "$D/tools/import_assets.ps1"
powershell -ExecutionPolicy Bypass -File "$D/tools/import_assets_d4.ps1"
foreach ($s in "build", "build_d2", "terrain_d3", "terrain_d4_place", "build_d4") {
    python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/$s.json" --scene "$D/forest_cabin_d4.yun.scene.json" --log "$D/out/${s}_stderr.log" --max-chars 300
}
python -P docs/experiments/prompt_to_scene/scene_a/tools/mcp_run.py "$D/steps/build_d5.json" --scene "$D/forest_cabin_d5.yun.scene.json" --log "$D/out/build_d5_stderr.log" --max-chars 300
