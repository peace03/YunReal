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

if (Test-Path $OutDir) { Remove-Item -Recurse -Force $OutDir }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Copy-Tree([string]$RelPath) {
    $src = Join-Path $RepoRoot $RelPath
    $dst = Join-Path $OutDir $RelPath
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item -Recurse -Force $src $dst
}

# 1. 실행 파일 (게임 이름으로)
Copy-Item $exe (Join-Path $OutDir "$GameName.exe")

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
Copy-Tree "schemas"

# 5. TypeScript 게임플레이 툴체인: SDK 소스 + 네이티브 esbuild.exe (Node.js 없이 CLI 경로로 번들)
Copy-Tree "sdk\ts\src"
Copy-Tree "sdk\ts\node_modules\@esbuild\win32-x64"

# 5b. 외부 프로젝트: 매니페스트(배포용 engine_root ".")와 게임 폴더. 플레이어가 exe 옆 yunreal.project.json 을 자동 감지한다.
if ($Project) {
    $manifest.engine_root = "."
    # BOM 없는 UTF-8 JSON
    [System.IO.File]::WriteAllText((Join-Path $OutDir "yunreal.project.json"),
        (($manifest | ConvertTo-Json -Depth 8) + "`n"), (New-Object System.Text.UTF8Encoding($false)))
    foreach ($d in @("scenes", "materials", "scripts", "assets")) {
        $src = Join-Path $Project $d
        if (Test-Path $src) { Copy-Item -Recurse -Force $src (Join-Path $OutDir $d) }
    }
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

$sizeMb = [math]::Round(((Get-ChildItem $OutDir -Recurse -File | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host "==> 패키지 완료: $OutDir ($sizeMb MB)"
