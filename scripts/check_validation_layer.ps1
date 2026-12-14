# Vulkan 검증 레이어가 실제로 로드되는지, 그리고 레이어가 빠졌을 때 "validation_errors 0"이 통과로
# 둔갑하지 않는지 확인한다. 빌드된 yr_rhi_tests(헤드리스 장치 생성 몇 초)만 쓰므로 GPU를 오래 잡지 않는다.
#   powershell -ExecutionPolicy Bypass -File scripts/check_validation_layer.ps1 [-Preset windows-msvc-debug]
# 1) 레이어 목록: vulkaninfo가 VK_LAYER_KHRONOS_validation 을 나열하는가
# 2) 로더 로그: VK_LOADER_DEBUG=layer 출력에 그 레이어를 인스턴스에 넣었다는 줄이 있는가
# 3) 엔진 보고: YR_REQUIRE_VALIDATION_LAYER=1 로 "[rhi][device]" 시험이 통과하는가(validation_layer_active)
# 4) 음성 대조: VK_LOADER_LAYERS_DISABLE 로 레이어를 막으면 같은 시험이 실패하고 경고가 찍히는가
[CmdletBinding()]
param(
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug"
)
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

$exe = Join-Path $RepoRoot "build\$Preset\tests\unit\rhi\yr_rhi_tests.exe"
if (-not (Test-Path $exe)) { throw "yr_rhi_tests.exe not found (build first): $exe" }
$layer = "VK_LAYER_KHRONOS_validation"
$failed = @()

Write-Host "VULKAN_SDK         = $env:VULKAN_SDK"
Write-Host "VK_ADD_LAYER_PATH  = $env:VK_ADD_LAYER_PATH"

# 1) 레이어 목록
$listed = $false
if (Get-Command vulkaninfo -ErrorAction SilentlyContinue) {
    $layers = cmd /c "vulkaninfo --summary 2>&1"
    $listed = [bool]($layers | Select-String -SimpleMatch $layer)
}
Write-Host "[1] layer listed by vulkaninfo: $listed"
if (-not $listed) { $failed += "layer list" }

function Invoke-RhiDeviceTest([hashtable]$Env) {
    $saved = @{}
    foreach ($k in $Env.Keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k, "Process"); [Environment]::SetEnvironmentVariable($k, $Env[$k], "Process") }
    try {
        $out = cmd /c "`"$exe`" `"[rhi][device]`" 2>&1"
        return @{ Code = $LASTEXITCODE; Out = $out }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k], "Process") }
    }
}

# 2) + 3) 로더 로그와 엔진 보고
$run = Invoke-RhiDeviceTest @{ VK_LOADER_DEBUG = "layer"; YR_REQUIRE_VALIDATION_LAYER = "1" }
$inserted = [bool]($run.Out | Select-String -Pattern "Insert(ed)? instance layer.*$layer")
Write-Host "[2] loader inserted $layer : $inserted"
if (-not $inserted) { $failed += "loader log" }
Write-Host "[3] [rhi][device] with YR_REQUIRE_VALIDATION_LAYER=1 exit code: $($run.Code)"
if ($run.Code -ne 0) { $failed += "engine report" }

# 4) 음성 대조: 레이어를 막으면 시험이 실패하고 엔진이 경고해야 한다
$neg = Invoke-RhiDeviceTest @{ VK_LOADER_LAYERS_DISABLE = $layer; YR_REQUIRE_VALIDATION_LAYER = "1" }
$warned = [bool]($neg.Out | Select-String -SimpleMatch "VK_LAYER_KHRONOS_validation is not available")
Write-Host "[4] layer disabled -> exit code $($neg.Code), engine warning: $warned"
if ($neg.Code -eq 0 -or -not $warned) { $failed += "negative control" }

if ($failed.Count -gt 0) {
    Write-Host "FAILED: $($failed -join ', ')"
    exit 1
}
Write-Host "OK: validation layer loads and its absence is reported"
