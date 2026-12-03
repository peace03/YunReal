[CmdletBinding()]
param(
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug",
    [switch]$Test,
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot

# 1. PATH / VULKAN_SDK / Vulkan ICD 환경 (run.ps1과 공유)
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

# 2. Locate Visual Studio 2022/2026 C++ toolchain via vswhere and import vcvars64.bat environment
$vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) {
    throw "vswhere.exe not found at $vswhere"
}
$vsInstall = & $vswhere -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsInstall) {
    throw "Visual Studio with VC x64 tools not found."
}
$vcvars = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    throw "vcvars64.bat not found at $vcvars"
}

$envLines = cmd /c "`"$vcvars`" >nul 2>&1 && set"
if ($LASTEXITCODE -ne 0) {
    throw "Failed to initialize vcvars64 environment."
}
foreach ($line in $envLines) {
    $idx = $line.IndexOf('=')
    if ($idx -gt 0) {
        $name = $line.Substring(0, $idx)
        $value = $line.Substring($idx + 1)
        [Environment]::SetEnvironmentVariable($name, $value, "Process")
    }
}

# Ensure shared CPM cache directory exists
if (-not $env:CPM_SOURCE_CACHE -and $env:LOCALAPPDATA) {
    $env:CPM_SOURCE_CACHE = (Join-Path $env:LOCALAPPDATA "YunReal\cpm-cache")
}
if ($env:CPM_SOURCE_CACHE) {
    New-Item -ItemType Directory -Force -Path $env:CPM_SOURCE_CACHE | Out-Null
}

$buildDir = Join-Path $RepoRoot "build\$Preset"
if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -Recurse -Force $buildDir
}

# 프로젝트 헤더를 include 하는데 의존성이 비어 있는(#deps 0) 오브젝트가 있으면 $true.
# ninja 는 시스템 헤더를 deps 에서 빼므로 #deps 0 자체는 정상일 수 있다. 서드파티(_deps)는 보지 않는다.
# ponytail: 프로젝트 헤더를 따옴표로 include 하는 관례에 기대며, #if 로 꺼진 include 는 구분하지 않는다.
function Test-HeaderDepsLost {
    if (-not (Test-Path (Join-Path $buildDir ".ninja_deps"))) { return $false }
    $lost = @(& ninja -C $buildDir -t deps) -match '^(?!_deps/).+\.obj: #deps 0,' -replace ': #deps 0,.*$'
    if (-not $lost) { return $false }

    $sources = @{}
    $prefix = $buildDir.Replace('\', '/') + '/'
    foreach ($entry in (Get-Content -Raw -Encoding UTF8 (Join-Path $buildDir "compile_commands.json") | ConvertFrom-Json)) {
        $sources[$entry.output.Replace('\', '/').Replace($prefix, '')] = $entry.file
    }
    foreach ($obj in $lost) {
        $src = $sources[$obj]
        if ($src -and (Test-Path -LiteralPath $src) -and
            (Select-String -LiteralPath $src -Pattern '^\s*#\s*include\s*"' -Quiet)) { return $true }
    }
    return $false
}

# 3. 콘솔 입력·출력 코드페이지를 UTF-8로 고정한다. CMake는 configure 때 cl /showIncludes 의 접두어를
# 입력 코드페이지로 해석해 저장하고, cl 은 출력 코드페이지로 쓰며, ninja 는 둘을 바이트로 비교한다.
# 어긋나면 오류 없이 헤더 의존성이 사라진다. (VSLANG은 영어 언어팩이 없으면 무시되므로 쓰지 않는다.)
$prevInputEncoding = [Console]::InputEncoding
$prevOutputEncoding = [Console]::OutputEncoding
Push-Location $RepoRoot
try {
    [Console]::InputEncoding = [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)

    if (Test-HeaderDepsLost) {
        Write-Warning "헤더 의존성이 유실된 빌드 디렉터리입니다. 지우고 처음부터 다시 빌드합니다: $buildDir"
        Remove-Item -Recurse -Force $buildDir
    }

    Write-Host "==> Configuring preset: $Preset"
    & cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "==> Building preset: $Preset"
    & cmake --build --preset $Preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    if (Test-HeaderDepsLost) {
        throw "헤더 의존성이 기록되지 않았습니다. 이 스크립트를 -Clean 으로 다시 실행하십시오: $buildDir"
    }

    if ($Test) {
        Write-Host "==> Testing preset: $Preset"
        & ctest --preset $Preset --output-on-failure
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
} finally {
    Pop-Location
    [Console]::InputEncoding = $prevInputEncoding
    [Console]::OutputEncoding = $prevOutputEncoding
}
