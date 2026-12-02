[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("editor", "player", "cli")]
    [string]$App,
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug",
    # 앱이 scripts/bg_input.ps1 의 백그라운드 입력(마우스·키보드를 뺏지 않는 PostMessage 채널)을 받게 한다.
    [switch]$BgInput,
    # 외부 게임 프로젝트 폴더. 지정하면 <Project>\yunreal.project.json 의 default_scene 을 --scene 으로 넘긴다.
    [string]$Project = "",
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
if ($Project) {
    $projectDir = (Resolve-Path -LiteralPath $Project).Path
    $manifestPath = Join-Path $projectDir "yunreal.project.json"
    if (-not (Test-Path $manifestPath)) { throw "프로젝트 매니페스트가 없습니다: $manifestPath" }
    $manifest = Get-Content -Raw -Encoding UTF8 $manifestPath | ConvertFrom-Json
    if ($App -ne "cli" -and $AppArgs -notcontains "--scene") {
        $AppArgs = @("--scene", (Join-Path $projectDir $manifest.default_scene)) + $AppArgs
    }
}
Push-Location $RepoRoot
try {
    if ($BgInput) { $AppArgs = @("--bg-input") + $AppArgs }
    & $exe @AppArgs
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
