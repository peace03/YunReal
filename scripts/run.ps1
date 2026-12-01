[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("editor", "player", "cli")]
    [string]$App,
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug",
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)

# 빌드된 YunReal 앱을 build.ps1과 같은 Vulkan 환경으로 실행한다.
#   powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -- --width 1280
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

$exe = Join-Path $RepoRoot "build/$Preset/apps/yunreal_$App/yunreal_$App.exe"
if (-not (Test-Path $exe)) {
    throw "실행 파일이 없습니다: $exe (먼저 scripts/build.ps1 -Preset $Preset 실행)"
}
Push-Location $RepoRoot
try {
    & $exe @AppArgs
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
