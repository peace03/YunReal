# build.ps1 / run.ps1이 dot-source하는 공용 런타임 환경 설정.
# Vulkan 로더가 레지스트리에서 ICD를 찾지 못하는 PC(드라이버 등록 손상, 일부 원격 세션)에서도
# 엔진 실행 파일이 GPU를 찾을 수 있게 한다.
$machinePath = [Environment]::GetEnvironmentVariable("Path", "Machine")
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
$env:Path = "$machinePath;$userPath"

if (-not $env:VULKAN_SDK) {
    $vk = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "Machine")
    if (-not $vk) { $vk = [Environment]::GetEnvironmentVariable("VULKAN_SDK", "User") }
    # 기본 설치 경로, 그다음 관리자 권한 없이 사용자 폴더에 푼 SDK(%LOCALAPPDATA%\YunReal\VulkanSDK\<버전>).
    foreach ($root in @("C:\VulkanSDK", $(if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA "YunReal\VulkanSDK" }))) {
        if ($vk -or -not $root -or -not (Test-Path $root)) { continue }
        $latest = Get-ChildItem $root -Directory | Sort-Object Name -Descending | Select-Object -First 1
        if ($latest) { $vk = $latest.FullName }
    }
    if ($vk) { $env:VULKAN_SDK = $vk }
}

if ($env:VULKAN_SDK -and (Test-Path "$env:VULKAN_SDK\Bin")) {
    $env:Path = "$env:VULKAN_SDK\Bin;$env:Path"
}

# 검증 레이어: 관리자 권한 없이 사용자 폴더에 푼 SDK(%LOCALAPPDATA%\YunReal\VulkanSDK\<버전>)는 로더의
# 레지스트리(ExplicitLayers)에 등록되지 않는다. 그대로 두면 vk-bootstrap이 요청한 검증 레이어를 조용히 빼고
# validation_errors가 늘 0(거짓 음성)이 된다. 레지스트리에 이 SDK의 매니페스트가 없으면 SDK Bin을
# VK_ADD_LAYER_PATH 앞에 붙인다(기존 값 유지, 프로세스 범위, HKLM 수정 없음).
$layerManifest = if ($env:VULKAN_SDK) { Join-Path $env:VULKAN_SDK "Bin\VkLayer_khronos_validation.json" }
if ($layerManifest -and (Test-Path $layerManifest)) {
    $registered = $false
    foreach ($key in @("HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers", "HKCU:\SOFTWARE\Khronos\Vulkan\ExplicitLayers")) {
        $props = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
        if ($props -and ($props.PSObject.Properties.Name -contains $layerManifest)) { $registered = $true }
    }
    $layerDir = Split-Path -Parent $layerManifest
    $current = @(($env:VK_ADD_LAYER_PATH -split ';') | Where-Object { $_ })
    if (-not $registered -and ($current -notcontains $layerDir)) {
        $env:VK_ADD_LAYER_PATH = (@($layerDir) + $current) -join ';'
    }
    # 레이어가 있는 PC의 시험은 레이어가 실제로 켜졌는지까지 확인한다(test_rhi.cpp "[rhi][device]").
    if (-not $env:YR_REQUIRE_VALIDATION_LAYER) { $env:YR_REQUIRE_VALIDATION_LAYER = "1" }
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

