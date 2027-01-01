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

# 경로 비교용 절대 경로 정규화: 상대 경로는 $Base 기준으로 붙이고 구분자, ".", ".." 를 정리한다
# (대소문자는 비교하는 쪽이 무시). GetFullPath 는 260자를 넘는 오브젝트 경로에서 예외를 던지므로 쓰지 않는다.
function ConvertTo-PathKey([string]$Path, [string]$Base) {
    $p = $Path.Replace('\', '/')
    if ($p -notmatch '^([A-Za-z]:|/)') { $p = $Base.Replace('\', '/').TrimEnd('/') + '/' + $p }
    $p = $p -replace '/(\./)+', '/'
    while ($p -match '/(?!\.\./)[^/]+/\.\./') { $p = $p -replace '/(?!\.\./)[^/]+/\.\./', '/' }
    return $p
}

# 프로젝트 헤더를 include 하는데 의존성이 비어 있는(#deps 0) 오브젝트가 있으면 $true, 없으면 $false.
# 판정할 수 없으면 throw 한다. 호출자는 이 경우 빌드 폴더를 지우면 안 된다.
# ninja 는 시스템 헤더를 deps 에서 빼므로 #deps 0 자체는 정상일 수 있다. 서드파티(_deps)는 보지 않는다.
# ponytail: 소스의 따옴표 include 로만 추정한다. 오탐 - #if 로 꺼졌거나 시스템 헤더를 따옴표로 쓴 TU.
# 미탐 - 프로젝트 헤더를 <> 로만 include 하는 TU, 일부 헤더만 누락된 경우. 정밀 판정이 필요하면 cl /sourceDependencies.
function Test-HeaderDepsLost {
    $ErrorActionPreference = "Continue"   # ninja 의 stderr 가 종료 오류가 되지 않게 한다
    $deps = @(& ninja -C $buildDir -t deps)
    $ninjaExit = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($ninjaExit -ne 0) { throw "ninja -t deps 실패 (exit $ninjaExit)" }
    if (-not ($deps -match ': #deps \d+,')) { throw "ninja -t deps 출력에 의존성 항목이 없습니다." }

    # ninja 와 compile_commands 는 절대·상대 표기가 다를 수 있으므로 양쪽 다 절대 경로로 맞춘 뒤 비교·제외한다.
    $thirdParty = (ConvertTo-PathKey "_deps" $buildDir) + "/"
    $lost = @($deps -match '\.obj: #deps 0,' -replace ': #deps 0,.*$' |
        ForEach-Object { ConvertTo-PathKey $_ $buildDir } |
        Where-Object { -not $_.StartsWith($thirdParty, [StringComparison]::OrdinalIgnoreCase) })
    if (-not $lost) { return $false }

    $sources = @{}
    foreach ($entry in (Get-Content -Raw -Encoding UTF8 (Join-Path $buildDir "compile_commands.json") | ConvertFrom-Json)) {
        if ($entry.output) {
            $base = $buildDir
            if ($entry.directory) { $base = ConvertTo-PathKey $entry.directory $buildDir }
            $sources[(ConvertTo-PathKey $entry.output $base)] = ConvertTo-PathKey $entry.file $base
        }
    }
    $unknown = @()
    foreach ($obj in $lost) {
        $src = $sources[$obj]
        if (-not $src -or -not (Test-Path -LiteralPath $src)) { $unknown += $obj; continue }
        if (Select-String -LiteralPath $src -Pattern '^\s*#\s*include\s*"' -Quiet) { return $true }
    }
    if ($unknown) { throw "compile_commands.json 에서 소스를 찾지 못한 오브젝트 $($unknown.Count)개 (예: $($unknown[0]))" }
    return $false
}

# 3. 콘솔 입력·출력 코드페이지를 UTF-8로 고정한다. CMake는 configure 때 cl /showIncludes 의 접두어를
# 입력 코드페이지로 해석해 저장하고, cl 은 출력 코드페이지로 쓰며, ninja 는 둘을 바이트로 비교한다.
# 어긋나면 오류 없이 헤더 의존성이 사라진다. (VSLANG은 영어 언어팩이 없으면 무시되므로 쓰지 않는다.)
$prevInputEncoding = [Console]::InputEncoding
$prevOutputEncoding = [Console]::OutputEncoding
Push-Location $RepoRoot
$exitCode = 0
try {
    [Console]::InputEncoding = [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false)

    # try 안에서 exit 하지 않는다. 실패하면 루프를 빠져나가 finally 로 복원한 뒤 맨 끝에서 종료한다.
    :steps do {
        if (Test-Path (Join-Path $buildDir ".ninja_deps")) {
            $lost = $false
            try { $lost = Test-HeaderDepsLost }
            catch { Write-Warning "헤더 의존성 상태를 판정할 수 없어 빌드 폴더를 그대로 둡니다: $_" }
            if ($lost) {
                Write-Warning "헤더 의존성이 유실된 빌드 디렉터리입니다. 지우고 처음부터 다시 빌드합니다: $buildDir"
                Remove-Item -Recurse -Force $buildDir
            }
        }

        Write-Host "==> Configuring preset: $Preset"
        & cmake --preset $Preset
        if ($LASTEXITCODE -ne 0) { $exitCode = $LASTEXITCODE; break steps }

        Write-Host "==> Building preset: $Preset"
        & cmake --build --preset $Preset
        if ($LASTEXITCODE -ne 0) { $exitCode = $LASTEXITCODE; break steps }

        # 빌드 후에는 판정 불가(throw)도 그대로 실패 처리한다.
        if (Test-HeaderDepsLost) {
            throw "헤더 의존성이 기록되지 않았습니다. 이 스크립트를 -Clean 으로 다시 실행하십시오: $buildDir"
        }

        if ($Test) {
            Write-Host "==> Testing preset: $Preset"
            # 이 셸이 강제로 끊겨도 ctest 가 혼자 남지 않게 한다.
            . (Join-Path $PSScriptRoot "kill_on_close_job.ps1")
            Enter-KillOnCloseJob
            try { & ctest --preset $Preset --output-on-failure }
            finally { Exit-KillOnCloseJob }
            if ($LASTEXITCODE -ne 0) { $exitCode = $LASTEXITCODE; break steps }
        }
    } while ($false)
} finally {
    Pop-Location
    [Console]::InputEncoding = $prevInputEncoding
    [Console]::OutputEncoding = $prevOutputEncoding
}
if ($exitCode -ne 0) { exit $exitCode }
