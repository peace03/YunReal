# 에디터의 "업데이트" 버튼이 창 없이 실행하는 엔진 업데이트 스크립트.
#   powershell -ExecutionPolicy Bypass -File scripts/update_engine.ps1 [-EditorPid <pid>] [-Scene <장면>] [-Project <게임 폴더>]
#
# 순서: 에디터 종료 대기 -> main·깨끗한 트리 확인 -> git pull --ff-only -> 실행 파일 백업 -> 릴리스 증분 빌드
#       -> yunreal sync-project -> 에디터 다시 열기.
# 받기·빌드가 실패하면 소스와 실행 파일을 이전 상태로 되돌린 뒤 이전 에디터를 다시 연다.
# 기록: build/update/logs/update_<시각>.log, 에디터에 보여 줄 결과: build/update/result.txt.
# 종료 코드: 0 = 업데이트 완료, 1 = 실패(엔진은 이전 상태).
[CmdletBinding()]
param(
    [int]$EditorPid = 0,
    [string]$Scene = "",
    [string]$Project = "",
    [switch]$Headless,              # 다시 여는 에디터도 창 없이 실행한다(시험용)
    [int]$ExitTimeoutSec = 120
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Preset = "windows-msvc-release"
$BuildDir = Join-Path $RepoRoot "build\$Preset"
$UpdateDir = Join-Path $RepoRoot "build\update"
$BackupDir = Join-Path $UpdateDir "backup"
$ResultFile = Join-Path $UpdateDir "result.txt"
$LogDir = Join-Path $UpdateDir "logs"
New-Item -ItemType Directory -Force -Path $LogDir | Out-Null
$LogFile = Join-Path $LogDir ("update_{0}.log" -f (Get-Date -Format "yyyyMMdd_HHmmss_fff"))
$Utf8 = New-Object System.Text.UTF8Encoding($false)
try { [Console]::OutputEncoding = $Utf8 } catch { }

# git 이 암호를 묻는 창을 띄우지 않게 한다.
$env:GIT_TERMINAL_PROMPT = "0"
$env:GCM_INTERACTIVE = "never"
$env:SSH_ASKPASS_REQUIRE = "never"

function Write-Log([string]$Text) {
    [IO.File]::AppendAllText($LogFile, "$Text`r`n", $Utf8)
    [Console]::Out.WriteLine($Text)
}
function Write-Step([string]$Text) { Write-Log ("[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $Text) }

# 출력을 한 줄씩 로그에 남기고 종료 코드를 돌려준다. (PS 5.1 은 네이티브 stderr 를 오류로 감싸므로 Continue 로 둔다.)
function Invoke-Logged([string]$Exe, [string[]]$Arguments) {
    $ErrorActionPreference = "Continue"
    & $Exe @Arguments 2>&1 | ForEach-Object { Write-Log "    $_" }
    return $LASTEXITCODE
}
function Get-Git([string[]]$Arguments) {
    $ErrorActionPreference = "Continue"
    $out = @(& git -C $RepoRoot @Arguments 2>$null)
    if ($LASTEXITCODE -ne 0) { throw "git $($Arguments -join ' ') 실패(코드 $LASTEXITCODE)" }
    return ($out -join "`n").Trim()
}

function Get-Binaries([string]$Root) {
    foreach ($sub in @("apps", "engine")) {
        $dir = Join-Path $Root $sub
        if (Test-Path -LiteralPath $dir) {
            Get-ChildItem -LiteralPath $dir -Recurse -File | Where-Object { $_.Extension -in @(".exe", ".dll", ".pdb") }
        }
    }
}
function Remove-Backup { if (Test-Path -LiteralPath $BackupDir) { Remove-Item -LiteralPath $BackupDir -Recurse -Force } }
function Backup-Binaries {
    Remove-Backup
    foreach ($f in @(Get-Binaries $BuildDir)) {
        $dst = Join-Path $BackupDir $f.FullName.Substring($BuildDir.Length + 1)
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        Copy-Item -LiteralPath $f.FullName -Destination $dst
    }
}
# 빌드 폴더의 DLL 은 공용 캐시로 가는 하드 링크일 수 있다. 덮어쓰면 캐시까지 바뀌므로 지운 뒤 복사한다.
function Restore-Binaries {
    foreach ($f in @(Get-Binaries $BuildDir)) {
        if (-not (Test-Path -LiteralPath (Join-Path $BackupDir $f.FullName.Substring($BuildDir.Length + 1)))) {
            Remove-Item -LiteralPath $f.FullName -Force
        }
    }
    foreach ($f in @(Get-Binaries $BackupDir)) {
        $dst = Join-Path $BuildDir $f.FullName.Substring($BackupDir.Length + 1)
        if (Test-Path -LiteralPath $dst) {
            $now = Get-Item -LiteralPath $dst
            if ($now.Length -eq $f.Length -and $now.LastWriteTimeUtc -eq $f.LastWriteTimeUtc) { continue }
            Remove-Item -LiteralPath $dst -Force
        }
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        Copy-Item -LiteralPath $f.FullName -Destination $dst
    }
}

# 이 빌드 폴더의 실행 파일을 쓰는 프로그램이 있으면 링크가 실패한다. 받기 전에 확인한다.
function Get-RunningEngineNames {
    $prefix = "$BuildDir\"
    # 이름으로 먼저 거른다: 모든 프로세스의 Path 를 읽으면 몇 초가 걸린다.
    @(Get-Process -Name "yunreal_*", "yr_*" -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase) } |
        ForEach-Object { "$($_.ProcessName)($($_.Id))" })
}

function Start-Editor {
    # 실행 옵션은 run.ps1 이 정한다(-PrintCommand).
    $printArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $PSScriptRoot "run.ps1"))
    if ($Project) {
        $printArgs += @("-Launch", "editor", "-Project", $Project)
    } else {
        $usePreset = if (Test-Path -LiteralPath (Join-Path $BuildDir "apps\yunreal_editor\yunreal_editor.exe")) { $Preset } else { "windows-msvc-debug" }
        $printArgs += @("-App", "editor", "-Preset", $usePreset)
    }
    $printArgs += "-PrintCommand"
    $ErrorActionPreference = "Continue"
    $lines = @(& powershell @printArgs 2>&1 | ForEach-Object { "$_" })
    $code = $LASTEXITCODE
    $ErrorActionPreference = "Stop"
    if ($code -ne 0) { throw ($lines -join "`n") }
    $command = $lines[-1] | ConvertFrom-Json
    $editorArgs = @($command.args)
    if ($Scene) { $editorArgs += @("--scene", $Scene) }   # 뒤의 --scene 이 이긴다
    $editorArgs += @("--update-result", $ResultFile)
    if ($Headless) { $editorArgs += @("--headless", "--out", $UpdateDir) }
    . (Join-Path $PSScriptRoot "vulkan_env.ps1")
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $command.exe
    $psi.Arguments = ($editorArgs | Where-Object { $_ } | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $psi.WorkingDirectory = $RepoRoot
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true   # 콘솔만 숨긴다. 에디터 창은 뜬다.
    $p = [System.Diagnostics.Process]::Start($psi)
    Write-Step "에디터를 다시 열었습니다(PID $($p.Id))."
}

$ok = $false
$message = ""
$oldHead = ""
$pulled = $false
$backedUp = $false
$relaunch = $true
$lock = $null
try {
    Write-Step "엔진 업데이트 시작: $RepoRoot"
    try { $lock = [IO.File]::Open((Join-Path $UpdateDir "update.lock"), "OpenOrCreate", "ReadWrite", "None") }
    catch { $relaunch = $false; throw "다른 업데이트가 이미 실행 중입니다." }

    if ($EditorPid -gt 0) {
        $editor = Get-Process -Id $EditorPid -ErrorAction SilentlyContinue
        if ($editor -and -not $editor.WaitForExit($ExitTimeoutSec * 1000)) {
            $relaunch = $false   # 아직 열려 있다
            throw "에디터(PID $EditorPid)가 $ExitTimeoutSec 초 안에 끝나지 않았습니다."
        }
        Write-Step "에디터가 종료됐습니다."
    }

    if (-not (Test-Path -LiteralPath (Join-Path $RepoRoot ".git"))) { throw "엔진 폴더가 git 저장소가 아닙니다." }
    $branch = try { Get-Git @("symbolic-ref", "--quiet", "--short", "HEAD") } catch { "분리된 HEAD" }
    if ($branch -ne "main") { throw "엔진 폴더가 main 브랜치가 아닙니다(현재: $branch)." }
    $dirty = Get-Git @("status", "--porcelain", "--untracked-files=no")
    if ($dirty) { Write-Log $dirty; throw "엔진 폴더에 커밋하지 않은 변경이 있습니다." }

    # 크래시 처리기처럼 에디터보다 조금 늦게 끝나는 프로세스는 기다려 준다.
    $running = Get-RunningEngineNames
    for ($i = 0; $running -and $i -lt 20; $i++) { Start-Sleep -Milliseconds 500; $running = Get-RunningEngineNames }
    if ($running) { throw "엔진 프로그램이 실행 중입니다: $($running -join ', '). 닫고 다시 시도하십시오." }

    $oldHead = Get-Git @("rev-parse", "HEAD")
    Write-Step "git pull --ff-only origin main (현재 $($oldHead.Substring(0, 9)))"
    $code = Invoke-Logged "git" @("-C", $RepoRoot, "-c", "core.askPass=", "pull", "--ff-only", "origin", "main")
    if ($code -ne 0) { throw "새 버전을 받지 못했습니다(git pull 코드 $code)." }
    $newHead = Get-Git @("rev-parse", "HEAD")
    $pulled = $newHead -ne $oldHead

    Write-Step "실행 파일 백업"
    Backup-Binaries
    $backedUp = $true

    Write-Step "릴리스 증분 빌드($($newHead.Substring(0, 9)))"
    $code = Invoke-Logged "powershell" @("-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
        (Join-Path $PSScriptRoot "build.ps1"), "-Preset", $Preset)
    if ($code -ne 0) { throw "빌드에 실패했습니다(코드 $code)." }
    if (-not (Test-Path -LiteralPath (Join-Path $BuildDir "apps\yunreal_editor\yunreal_editor.exe"))) { throw "빌드 뒤에 에디터 실행 파일이 없습니다." }

    $ok = $true
    $message = "엔진을 업데이트했습니다($($oldHead.Substring(0, 9)) → $($newHead.Substring(0, 9)))."
    if ($Project) {
        Write-Step "프로젝트 동기화: $Project"
        $code = Invoke-Logged (Join-Path $RepoRoot "yunreal.cmd") @("sync-project", "--project", $Project)
        if ($code -ne 0) { $message += " 프로젝트 동기화는 실패했습니다. 로그: $LogFile" }
    }
} catch {
    $message = "$_"
    Write-Step "실패: $message"
    try {
        if ($pulled) {
            # 트리가 깨끗한 것을 확인하고 받았으므로 받은 커밋만 되돌린다. --keep 은 그 사이 고친 파일이 있으면 멈춘다.
            Write-Step "소스를 $($oldHead.Substring(0, 9)) 로 되돌립니다."
            if ((Invoke-Logged "git" @("-C", $RepoRoot, "reset", "--keep", $oldHead)) -ne 0) { throw "소스를 되돌리지 못했습니다." }
        }
        if ($backedUp) { Write-Step "실행 파일을 되돌립니다."; Restore-Binaries }
        $message = "업데이트 실패: $message 이전 버전을 그대로 씁니다."
    } catch {
        $message = "업데이트 실패: $message 되돌리기도 실패했습니다: $_ 백업: $BackupDir"
        $backedUp = $false   # 백업을 남긴다
        Write-Step $message
    }
}

# 여기부터는 업데이트 성패와 무관하다: 결과를 남기고 에디터를 다시 연다.
try {
    if ($ok -or $backedUp) { Remove-Backup }
    $state = if ($ok) { "ok" } else { "failed" }
    if ($lock) { [IO.File]::WriteAllText($ResultFile, "$state`n$($message -replace '\s*[\r\n]+\s*', ' ')`n$LogFile`n", $Utf8) }
    Write-Step $message
    if ($relaunch) { Start-Editor }
} catch {
    Write-Step "에디터를 다시 열지 못했습니다: $_"
} finally {
    if ($lock) { $lock.Dispose() }
}
if ($ok) { exit 0 }
exit 1
