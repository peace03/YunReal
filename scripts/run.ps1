# 빌드된 YunReal 앱을 build.ps1과 같은 Vulkan 환경으로 실행한다.
#   powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player -- --width 1280
#   powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -Launch play -Project <게임 폴더>
#
# -Launch play|editor|package|mcp 는 외부 게임 프로젝트의 *.bat·.mcp.json 이 부르는 유일한 진입점이다. 실행 옵션은
# 여기에만 두므로 엔진을 갱신하면 기존 프로젝트에도 반영된다.
# 그 밖의 스크립트 옵션: -App editor|player|cli, -Preset windows-msvc-debug|windows-msvc-release, -Project <폴더>,
# -BgInput(scripts/bg_input.ps1 의 백그라운드 입력), -PrintCommand(실행하지 않고 실행할 명령을 JSON 으로 출력).
# 나머지 인자(--headless, --out 등)는 그대로 앱에 넘긴다.
# param() 을 두지 않는다: PowerShell 바인더는 --out 을 공통 매개변수(-OutVariable 등)와 모호하다고 거부한다.
$ErrorActionPreference = "Stop"
$App = ""; $Preset = ""; $Project = ""; $Launch = ""; $BgInput = $false; $PrintCommand = $false
$AppArgs = @()
for ($i = 0; $i -lt $args.Count; $i++) {
    $a = [string]$args[$i]
    if ($a -eq "--") {
        if ($i + 1 -lt $args.Count) { $AppArgs += @($args[($i + 1)..($args.Count - 1)]) }
        break
    }
    if ($a -in @("-App", "-Preset", "-Project", "-Launch")) {
        if ($i + 1 -ge $args.Count) { throw "$a 에 값이 필요합니다." }
        Set-Variable -Name $a.Substring(1) -Value ([string]$args[++$i])
    }
    elseif ($a -eq "-BgInput") { $BgInput = $true }
    elseif ($a -eq "-PrintCommand") { $PrintCommand = $true }
    else { $AppArgs += $args[$i] }
}
if ($Launch -and $Launch -notin @("play", "editor", "package", "mcp")) { throw "-Launch 는 play, editor, package, mcp 중 하나입니다: $Launch" }
if (-not $Launch -and $App -notin @("editor", "player", "cli")) { throw "-App editor|player|cli 또는 -Launch play|editor|package|mcp 를 지정하십시오." }
if ($Preset -and $Preset -notin @("windows-msvc-debug", "windows-msvc-release")) { throw "알 수 없는 -Preset: $Preset" }
if ($Launch -and -not $Project) { throw "-Launch 에는 -Project <게임 폴더> 가 필요합니다." }

$RepoRoot = Split-Path -Parent $PSScriptRoot
# mcp 의 표준 출력은 JSON-RPC 전용이다. 여기서는 아무것도 쓰지 않는다.
if ($Launch -ne "mcp") {
    try { [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false) } catch { }
}
. (Join-Path $PSScriptRoot "vulkan_env.ps1")

$projectDir = ""
$manifest = $null
if ($Project) {
    $projectDir = (Resolve-Path -LiteralPath $Project).ProviderPath.TrimEnd('\')
    $manifestPath = Join-Path $projectDir "yunreal.project.json"
    if (-not (Test-Path -LiteralPath $manifestPath)) { throw "프로젝트 매니페스트가 없습니다: $manifestPath" }
    $manifest = Get-Content -Raw -Encoding UTF8 -LiteralPath $manifestPath | ConvertFrom-Json
}
# 실행할 씬: active_scene, 없으면 default_scene, 둘 다 없으면 scenes/main (플레이어의 매니페스트 읽기와 같다).
$sceneRel = @($manifest.active_scene, $manifest.default_scene, "scenes/main.yun.scene.json") | Where-Object { $_ } | Select-Object -First 1

# TypeScript 게임플레이는 sdk/ts/node_modules 의 esbuild 가 없으면 조용히 실행되지 않는다. 먼저 확인한다.
# (git 워크트리는 플레이어처럼 원래 저장소의 sdk/ts 도 본다.)
function Assert-ScriptToolchain {
    if (-not $projectDir) { return }
    if (-not (Get-ChildItem -LiteralPath (Join-Path $projectDir "scripts") -Filter "*.ts" -Recurse -ErrorAction SilentlyContinue)) { return }
    $roots = @($RepoRoot)
    $git = Join-Path $RepoRoot ".git"
    if (Test-Path -LiteralPath $git -PathType Leaf) {
        $line = Get-Content -LiteralPath $git -Encoding UTF8 -TotalCount 1
        if ($line -match '^gitdir:\s*(.+?)[\\/]\.git[\\/]') { $roots += $Matches[1] }
    }
    foreach ($r in $roots) {
        if (Test-Path -LiteralPath (Join-Path $r "sdk\ts\node_modules\@esbuild\win32-x64\esbuild.exe")) { return }
    }
    throw "sdk/ts/node_modules 가 없어 TypeScript 스크립트(scripts/*.ts)를 실행할 수 없습니다. 한 번만 실행하십시오: npm ci --prefix `"$(Join-Path $RepoRoot 'sdk\ts')`""
}

if ($Launch -eq "package") {
    Assert-ScriptToolchain
    $name = [string]$manifest.name
    if ($name -notmatch '^[A-Za-z0-9_-]+$') { throw "프로젝트 name 이 안전한 식별자가 아닙니다: $name" }
    $out = Join-Path $projectDir "dist\$name"
    $packageArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $PSScriptRoot "package.ps1"),
        "-Project", $projectDir, "-OutDir", $out) + $AppArgs
    if ($PrintCommand) { ConvertTo-Json @{ exe = "powershell"; args = $packageArgs } -Compress; exit 0 }
    & powershell @packageArgs
    exit $LASTEXITCODE
}

if ($Launch) {
    $App = if ($Launch -eq "editor") { "editor" } else { "player" }
    if (-not $Preset) {
        $Preset = "windows-msvc-release"
        if (-not (Test-Path -LiteralPath (Join-Path $RepoRoot "build\$Preset\apps\yunreal_$App\yunreal_$App.exe"))) { $Preset = "windows-msvc-debug" }
    }
    $scene = Join-Path $projectDir $sceneRel
    if ($Launch -eq "editor") {
        Assert-ScriptToolchain
        $AppArgs = @("--scene", $scene) + $AppArgs
    } elseif ($Launch -eq "mcp") {
        $AppArgs = @("--project", $projectDir, "--mcp") + $AppArgs
    } else {
        Assert-ScriptToolchain
        $defaults = @("--project", $projectDir)
        $playScript = Join-Path $projectDir "scripts\play.luau"
        # play.luau 가 있는 프로젝트는 타이틀·일시정지·설정 화면까지 켠다. 없으면(이전 템플릿) 장면만 실행한다.
        if (Test-Path -LiteralPath $playScript) { $defaults += @("--play", $playScript, "--frontend-ui") }
        $AppArgs = $defaults + $AppArgs
    }
}
if (-not $Preset) { $Preset = "windows-msvc-debug" }
$exe = Join-Path $RepoRoot "build\$Preset\apps\yunreal_$App\yunreal_$App.exe"
if (-not (Test-Path -LiteralPath $exe) -and -not $PrintCommand) {
    throw "실행 파일이 없습니다: $exe (먼저 scripts/build.ps1 -Preset $Preset 실행)"
}
if (-not $Launch -and $projectDir -and $App -ne "cli" -and $AppArgs -notcontains "--scene") {
    $AppArgs = @("--scene", (Join-Path $projectDir $sceneRel)) + $AppArgs
}
if ($BgInput) { $AppArgs = @("--bg-input") + $AppArgs }
if ($PrintCommand) { ConvertTo-Json @{ exe = $exe; args = @($AppArgs) } -Compress; exit 0 }

if ($Launch -eq "mcp") {
    # 표준 입출력을 그대로 물려준다. PowerShell 파이프라인을 거치면 JSON-RPC 바이트가 다시 인코딩된다.
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($AppArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    $psi.WorkingDirectory = $RepoRoot
    $psi.UseShellExecute = $false
    $p = [System.Diagnostics.Process]::Start($psi)
    $p.WaitForExit()
    exit $p.ExitCode
}

Push-Location $RepoRoot
try {
    & $exe @AppArgs
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
