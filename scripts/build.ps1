[CmdletBinding()]
param(
    [ValidateSet("windows-msvc-debug", "windows-msvc-release")]
    [string]$Preset = "windows-msvc-debug",
    [switch]$Test,
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot

# 1. Refresh PATH and VULKAN_SDK from Windows Registry so newly installed tools work
$machinePath = [Environment]::GetEnvironmentVariable("Path", "Machine")
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
$env:Path = "$machinePath;$userPath"

if (-not $env:VULKAN_SDK) {
    $vk = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
    if (-not $vk) { $vk = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "User") }
    if (-not $vk -and (Test-Path "C:\VulkanSDK")) {
        $latest = Get-ChildItem "C:\VulkanSDK" -Directory | Sort-Object Name -Descending | Select-Object -First 1
        if ($latest) { $vk = $latest.FullName }
    }
    if ($vk) { $env:VULKAN_SDK = $vk }
}

if ($env:VULKAN_SDK -and (Test-Path "$env:VULKAN_SDK\Bin")) {
    $env:Path = "$env:VULKAN_SDK\Bin;$env:Path"
}

# If Vulkan Loader cannot auto-discover ICD from registry, locate DriverStore nv-vk64.json cleanly
if (-not $env:VK_ICD_FILENAMES -and (Get-Command vulkaninfo -ErrorAction SilentlyContinue)) {
    cmd /c "vulkaninfo --summary >nul 2>&1"
    if ($LASTEXITCODE -ne 0) {
        $nvVk = Get-ChildItem "C:\Windows\System32\DriverStore\FileRepository" -Filter "nv-vk64.json" -Recurse -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending |
            Select-Object -First 1
        if ($nvVk) {
            $env:VK_ICD_FILENAMES = $nvVk.FullName
        }
    }
}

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

Push-Location $RepoRoot
try {
    Write-Host "==> Configuring preset: $Preset"
    & cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "==> Building preset: $Preset"
    & cmake --build --preset $Preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    if ($Test) {
        Write-Host "==> Testing preset: $Preset"
        & ctest --preset $Preset --output-on-failure
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
} finally {
    Pop-Location
}
