[CmdletBinding()]
param(
    [string]$OutDir = "",
    [switch]$SkipBuild,
    # 외부 게임 프로젝트 폴더. 지정하면 dist\<name>\<name>.exe 로 독립 실행 패키지를 만든다.
    [string]$Project = ""
)

# 플레이 가능한 아레나 데모(YunRealArena) 배포 폴더를 만든다 (Release 빌드).
#   powershell -ExecutionPolicy Bypass -File scripts/package.ps1
# 결과: dist/YunRealArena/ — 폴더째 복사해 YunRealArena.exe를 더블클릭하면 실행된다.
# 대상 PC에 필요한 것: Vulkan 1.3 지원 GPU 드라이버뿐 (Node.js, Vulkan SDK, VC 재배포 패키지 불필요).
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Preset = "windows-msvc-release"
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

$GameName = "YunRealArena"
if ($Project) {
    $Project = (Resolve-Path -LiteralPath $Project).Path
    $manifestPath = Join-Path $Project "yunreal.project.json"
    if (-not (Test-Path $manifestPath)) { throw "프로젝트 매니페스트가 없습니다: $manifestPath" }
    $manifest = Get-Content -Raw -Encoding UTF8 $manifestPath | ConvertFrom-Json
    $GameName = $manifest.name
    if ($GameName -notmatch '^[A-Za-z0-9_-]+$') { throw "프로젝트 name 이 안전한 식별자가 아닙니다: $GameName" }
}
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot "dist\$GameName" }

if (-not $SkipBuild) {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "build.ps1") -Preset $Preset
    if ($LASTEXITCODE -ne 0) { throw "Release 빌드 실패 (exit $LASTEXITCODE)" }
}

$exe = Join-Path $RepoRoot "build\$Preset\apps\yunreal_player\yunreal_player.exe"
if (-not (Test-Path $exe)) { throw "플레이어 실행 파일이 없습니다: $exe" }

# 결과 폴더는 지우고 새로 만든다. 프로젝트 폴더 자체나 그 상위 폴더를 지우지 않고, 링크(junction)는 먼저 링크만 끊는다:
# Windows PowerShell 의 재귀 삭제는 링크를 따라가 대상(예: 엔진의 .claude/skills)까지 지운다.
function Remove-OutputTree([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    if ((Get-Item -LiteralPath $Path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        [IO.Directory]::Delete($Path)
        return
    }
    foreach ($child in (Get-ChildItem -LiteralPath $Path -Force -Directory)) { Remove-OutputTree $child.FullName }
    Remove-Item -LiteralPath $Path -Recurse -Force
}
$outFullPath = [IO.Path]::GetFullPath($OutDir).TrimEnd('\') + '\'
foreach ($keep in @($RepoRoot, $Project)) {
    if ($keep -and ($keep.TrimEnd('\') + '\').StartsWith($outFullPath, [StringComparison]::OrdinalIgnoreCase)) {
        throw "-OutDir 는 엔진·프로젝트 폴더(또는 그 상위 폴더)일 수 없습니다: $OutDir"
    }
}
Remove-OutputTree $OutDir
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Copy-Tree([string]$RelPath) {
    $src = Join-Path $RepoRoot $RelPath
    $dst = Join-Path $OutDir $RelPath
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item -Recurse -Force $src $dst
}

# 셰이더 SPIR-V 캐시를 미리 채운다: 패키지를 headless 로 한 번 돌려 dist\shader-cache 에 쓴다.
# 플레이어는 exe 옆 shader-cache 를 읽기 전용 캐시로 쓰므로(asset::create_slang_compiler) 대상 PC 의 첫 실행도
# Slang 컴파일을 건너뛴다. 키가 절대 경로가 아닌 내용 기준이라 다른 폴더·PC 에서도 맞고, 셰이더가 다르면 그냥
# 다시 컴파일한다. 실패해도 패키지는 그대로 동작하므로(첫 실행만 느림) 경고만 남긴다.
# 패키징 PC 경로(사용자 이름 등)가 SPIR-V 디버그 문자열·진단에 실리지 않도록 dist 를 빈 드라이브 문자에
# subst 해 그 경로에서 실행한다. subst 를 못 하면 개인 경로가 담긴 캐시를 만들지 않고 건너뛴다.
function Initialize-ShaderCache {
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) ("yr_package_warm_" + [guid]::NewGuid().ToString("N"))
    $prevCache = $env:YR_SHADER_CACHE_DIR
    $prevUser = $env:YR_USER_DATA_DIR
    $drive = $null
    $cache = Join-Path $OutDir "shader-cache"
    try {
        # 시스템 전체에서 쓰이는 드라이브 문자를 모은다: 이 로그온 세션의 논리 드라이브(subst·네트워크 포함),
        # subst 목록, WMI 로컬 디스크와 네트워크 연결(끊긴 영구 매핑 포함). 고른 문자를 다른 프로세스가 먼저
        # 차지하면 subst 가 실패하므로, 매핑 결과까지 확인해 실패면 캐시를 싣지 않는다.
        $used = @([System.IO.Directory]::GetLogicalDrives() | ForEach-Object { $_.Substring(0, 1).ToUpper() })
        $used += @(& subst.exe | ForEach-Object { if ($_ -match '^([A-Za-z]):') { $Matches[1].ToUpper() } })
        $used += @(Get-CimInstance Win32_LogicalDisk -ErrorAction SilentlyContinue | ForEach-Object { $_.DeviceID.Substring(0, 1).ToUpper() })
        $used += @(Get-CimInstance Win32_NetworkConnection -ErrorAction SilentlyContinue |
            Where-Object { $_.LocalName } | ForEach-Object { $_.LocalName.Substring(0, 1).ToUpper() })
        $letter = @("Y", "X", "W", "V", "U", "T", "S", "R", "Q", "P") | Where-Object { $used -notcontains $_ } | Select-Object -First 1
        if (-not $letter) { throw "비어 있는 드라이브 문자가 없어 subst 할 수 없습니다." }
        $outFull = (Resolve-Path -LiteralPath $OutDir).Path.TrimEnd('\')
        & subst.exe "${letter}:" $outFull | Out-Null
        $substExit = $LASTEXITCODE
        if ($substExit -eq 0) { $drive = "${letter}:" }   # 이 함수가 만든 매핑만 finally 에서 지운다
        # subst.exe 의 목록 출력은 콘솔 코드페이지에 따라 한글 경로가 깨지므로, 탐침 파일로 매핑 대상을 확인한다.
        $probe = "yr_subst_probe_" + [guid]::NewGuid().ToString("N")
        New-Item -ItemType File -Path (Join-Path $outFull $probe) | Out-Null
        $mappedHere = $substExit -eq 0 -and (Test-Path -LiteralPath "${letter}:\$probe")
        Remove-Item -LiteralPath (Join-Path $outFull $probe) -Force
        if (-not $mappedHere) {
            throw "${letter}: 에 subst 하지 못했습니다(다른 프로세스가 같은 문자를 쓰는 중일 수 있음). 캐시에 '$OutDir' 경로가 실리지 않도록 건너뜁니다."
        }
        $runDir = "$drive\"

        New-Item -ItemType Directory -Force -Path $cache, $tmp | Out-Null
        $env:YR_SHADER_CACHE_DIR = Join-Path $runDir "shader-cache"
        $env:YR_USER_DATA_DIR = $tmp   # 사용자 세이브·설정을 건드리지 않는다
        $p = Start-Process -FilePath (Join-Path $runDir "$GameName.exe") -WorkingDirectory $runDir -PassThru -WindowStyle Hidden `
            -ArgumentList @("--headless", "--frames", "30", "--no-validation", "--out", "`"$tmp`"") `
            -RedirectStandardOutput (Join-Path $tmp "out.log") -RedirectStandardError (Join-Path $tmp "err.log")
        $null = $p.Handle   # 핸들을 잡아 두지 않으면 종료 후 ExitCode 가 비어 있다
        if (-not $p.WaitForExit(300000)) {
            Stop-Process -Id $p.Id -Force
            throw "headless 실행이 300초 안에 끝나지 않았습니다."
        }
        $count = @(Get-ChildItem $cache -Filter "*.spv" -File).Count
        if ($p.ExitCode -ne 0) { throw "headless 실행 실패 (exit $($p.ExitCode)), 캐시 항목 $count 개만 생성" }
        if ($count -eq 0) { throw "headless 실행은 끝났지만 캐시 항목이 0 개입니다 (캐시가 꺼졌거나 쓰기 실패)" }
        Write-Host "==> 셰이더 캐시 $count 개 생성: $cache"
    } catch {
        Write-Warning "셰이더 캐시를 미리 채우지 못했습니다. 패키지는 동작하지만 대상 PC 의 첫 실행은 셰이더를 컴파일해 느립니다: $_"
        if (@(Get-ChildItem $cache -File -ErrorAction SilentlyContinue).Count -eq 0) { Remove-Item -Recurse -Force $cache -ErrorAction SilentlyContinue }
    } finally {
        $env:YR_SHADER_CACHE_DIR = $prevCache
        $env:YR_USER_DATA_DIR = $prevUser
        if ($drive) { & subst.exe $drive /d | Out-Null }
        Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    }
}

# 1. 실행 파일 (게임 이름으로)
Copy-Item $exe (Join-Path $OutDir "$GameName.exe")
# Phase G4-b: 충돌 덤프를 쓰는 별도 프로세스 (YR_GPU_DIAG/YR_CRASH_DIR를 켤 때만 시작).
$crashHandler = Join-Path $RepoRoot "build\$Preset\engine\crash\yr_crash_handler.exe"
if (-not (Test-Path $crashHandler)) { throw "yr_crash_handler.exe 가 없습니다(엔진을 받은 뒤 다시 빌드하지 않은 빌드 폴더). -SkipBuild 없이 다시 실행하십시오." }
Copy-Item $crashHandler $OutDir

# 2. Slang 런타임 셰이더 컴파일러 (Vulkan SDK에서 앱 로컬 배포)
if (-not $env:VULKAN_SDK) { throw "VULKAN_SDK를 찾을 수 없어 slang DLL을 복사할 수 없습니다." }
Get-ChildItem (Join-Path $env:VULKAN_SDK "Bin") -Filter "slang*.dll" | Copy-Item -Destination $OutDir

# 3. MSVC 런타임 (앱 로컬 배포: VC 재배포 패키지 설치 불필요)
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$crt = Get-ChildItem (Join-Path $vs "VC\Redist\MSVC") -Directory |
    Sort-Object Name -Descending |
    ForEach-Object { Get-ChildItem (Join-Path $_.FullName "x64") -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue } |
    Select-Object -First 1
if (-not $crt) { throw "MSVC 재배포 CRT 폴더를 찾지 못했습니다." }
Get-ChildItem $crt.FullName -Filter "*.dll" | Copy-Item -Destination $OutDir

# 4. 런타임 에셋: 셰이더(런타임 Slang 컴파일), 샘플 게임, 스키마
Copy-Tree "shaders"
if (-not $Project) { Copy-Tree "samples\03_vertical_slice" }
Copy-Tree "samples\grass" # biome presets of grass.set and the Biome Grass panel
Copy-Tree "schemas"

# 5. TypeScript 게임플레이 툴체인: SDK 소스 + 네이티브 esbuild.exe (Node.js 없이 CLI 경로로 번들)
Copy-Tree "sdk\ts\src"
Copy-Tree "sdk\ts\node_modules\@esbuild\win32-x64"

# 5b. 외부 프로젝트: 매니페스트(배포용 engine_root ".")와 게임 폴더. 플레이어가 exe 옆 yunreal.project.json 을 자동 감지한다.
if ($Project) {
    $manifest.engine_root = "."
    # 더블클릭한 패키지도 PlayGame.bat 처럼 시작한다: 플레이어가 매니페스트의 두 항목을 읽는다.
    if (Test-Path -LiteralPath (Join-Path $Project "scripts\play.luau")) {
        $manifest | Add-Member -NotePropertyName play_script -NotePropertyValue "scripts/play.luau" -Force
        $manifest | Add-Member -NotePropertyName frontend_ui -NotePropertyValue $true -Force
    }
    # BOM 없는 UTF-8 JSON
    [System.IO.File]::WriteAllText((Join-Path $OutDir "yunreal.project.json"),
        (($manifest | ConvertTo-Json -Depth 8) + "`n"), (New-Object System.Text.UTF8Encoding($false)))
    # materials·assets 는 이전 구조, art·design/tuning 은 새 구조. active_scene 이 다른 폴더(slices/ 등)면 그 폴더도 싣는다.
    $dirs = @("scenes", "materials", "scripts", "assets", "art", "design\tuning")
    if ($manifest.active_scene) {
        $top = ([string]$manifest.active_scene -split '[\\/]')[0]
        if ($top -and $top -notin @(".", "..") -and $dirs -notcontains $top) { $dirs += $top }
    }
    foreach ($d in $dirs) {
        $src = Join-Path $Project $d
        $dst = Join-Path $OutDir $d
        if (Test-Path -LiteralPath $src) {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
            Copy-Item -LiteralPath $src -Destination $dst -Recurse -Force
        }
    }
    Initialize-ShaderCache
    $sizeMb = [math]::Round(((Get-ChildItem $OutDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
    Write-Host "==> 패키지 완료: $OutDir ($sizeMb MB)"
    return
}

# 6. 플레이 안내
@"
YunReal Arena — 오브 수집 데모

실행: YunRealArena.exe 더블클릭
목표: 60초 안에 빛나는 오브 3개를 드론으로 모두 수집
조작: W A S D 또는 방향키 = 드론 순회 궤도 이동, Esc = 종료
진행 상황(orbs N/3, ARENA CLEARED, time up)은 함께 뜨는 콘솔 창에 표시됩니다.

요구 사항: Windows 10/11 x64, Vulkan 1.3을 지원하는 GPU 드라이버
"@ | Out-File -Encoding utf8 (Join-Path $OutDir "README.txt")
Initialize-ShaderCache

$sizeMb = [math]::Round(((Get-ChildItem $OutDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "==> 패키지 완료: $OutDir ($sizeMb MB)"
