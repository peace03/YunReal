[CmdletBinding()]
param(
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-release",
    [int[]]$Widths = @(1920, 2560, 3840),
    [int[]]$Heights = @(1080, 1440, 2160),
    [int]$Frames = 600,
    [switch]$SkipBuild
)

# 실제 Sponza(Khronos glTF-Sample-Assets, CC-BY 4.0)로 렌더링 성능을 측정한다.
#   powershell -ExecutionPolicy Bypass -File scripts/bench_sponza.ps1
# 에셋은 저장소에 넣지 않고 처음 실행할 때 %LOCALAPPDATA%\YunReal\assets\Sponza 로 내려받는다.
# 프레임 시간은 (긴 실행 - 짧은 실행) / 프레임 차이로 계산해 로딩·셰이더 컴파일 시간을 뺀다.
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

if ($Widths.Count -ne $Heights.Count) { throw "-Widths와 -Heights의 개수가 같아야 합니다." }

if (-not $SkipBuild) {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build.ps1") -Preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "빌드 실패 (exit $LASTEXITCODE)" }
}
$exe = Join-Path $RepoRoot "build\$Preset\apps\yunreal_player\yunreal_player.exe"
if (-not (Test-Path $exe)) { throw "플레이어 실행 파일이 없습니다: $exe" }

# 1. 에셋 내려받기 (이미 있으면 건너뜀)
$assetRoot = Join-Path $env:LOCALAPPDATA "YunReal\assets\Sponza"
$gltfDir = Join-Path $assetRoot "glTF"
if (-not (Test-Path (Join-Path $gltfDir "Sponza.gltf"))) {
    Write-Host "==> Sponza 내려받는 중 (약 51MB)..."
    New-Item -ItemType Directory -Force -Path $gltfDir | Out-Null
    $api = "https://api.github.com/repos/KhronosGroup/glTF-Sample-Assets/contents/Models/Sponza/glTF"
    $files = Invoke-RestMethod -Uri $api -Headers @{ "User-Agent" = "yunreal-bench" }
    foreach ($f in $files) {
        if ($f.type -ne "file" -or $f.name -match '[\\/]' -or $f.name.StartsWith("..")) { continue }
        Invoke-WebRequest -Uri $f.download_url -OutFile (Join-Path $gltfDir $f.name) -UseBasicParsing
    }
    Invoke-WebRequest -UseBasicParsing -OutFile (Join-Path $assetRoot "LICENSE.md") `
        -Uri "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/Sponza/LICENSE.md"
}

# 2. 측정용 씬 (glTF 노드 스케일은 임포터가 적용하므로 Transform은 항등)
$scene = Join-Path $assetRoot "sponza_bench.yun.scene.json"
@'
{
  "version": "1.0",
  "settings": { "fixed_dt": 0.016666668, "seed": 42, "gravity": [0.0, -9.81, 0.0] },
  "entities": [
    { "id": "bench_camera", "components": {
        "Transform": { "position": [-10.0, 2.0, -0.4], "rotation_euler_deg": [5.0, -90.0, 0.0] },
        "Camera": { "fov_deg": 70.0, "near_plane": 0.1, "far_plane": 200.0, "primary": true } } },
    { "id": "sun", "components": {
        "Transform": { "rotation_euler_deg": [-60.0, 20.0, 0.0] },
        "DirectionalLight": { "color": [1.0, 0.95, 0.88], "intensity_lux": 100000.0, "cast_shadows": true },
        "SkyAtmosphere": { "sun_intensity": 20.0 },
        "PostProcessVolume": { "bloom_enabled": true, "taa_enabled": true, "volumetric_fog_enabled": true } } },
    { "id": "sponza", "components": {
        "Transform": { "scale": [1.0, 1.0, 1.0] },
        "MeshRenderer": { "mesh": "glTF/Sponza.gltf", "visible": true } } }
  ]
}
'@ | ForEach-Object { [IO.File]::WriteAllText($scene, $_, (New-Object System.Text.UTF8Encoding($false))) }  # BOM 없이: 씬 파서는 BOM을 거부한다

function Measure-Run([int]$n, [int]$w, [int]$h) {
    $out = Join-Path $env:TEMP "yr_bench_sponza"
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $line = (& $exe --scene $scene --headless --frames $n --width $w --height $h --no-validation --out $out 2>$null |
        Select-String '"ok"').Line
    $sw.Stop()
    if (-not $line) { throw "플레이어 실행 실패 (${w}x${h}, $n 프레임)" }
    $j = $line | ConvertFrom-Json
    [pscustomobject]@{ wall_ms = $sw.Elapsed.TotalMilliseconds; gpu_ms = $j.avg_gpu_ms }
}

Write-Host "==> Sponza 벤치마크 ($Preset, 프레임 $Frames)"
"{0,-11} {1,10} {2,8} {3,12}" -f "해상도", "프레임(ms)", "FPS", "GPU 평균(ms)"
for ($i = 0; $i -lt $Widths.Count; $i++) {
    $w = $Widths[$i]; $h = $Heights[$i]
    $short = Measure-Run 60 $w $h
    $long = @((Measure-Run ($Frames + 60) $w $h), (Measure-Run ($Frames + 60) $w $h)) | Sort-Object wall_ms | Select-Object -First 1
    $per = ($long.wall_ms - $short.wall_ms) / $Frames
    "{0,-11} {1,10:N2} {2,8:N0} {3,12:N2}" -f "${w}x${h}", $per, (1000 / $per), $long.gpu_ms
}
