# YunReal 새 게임 프로젝트 생성 GUI (NewProject.bat에서 실행)
# -NoUi: 창·메시지 상자 없이 같은 생성·에디터 실행 경로를 탄다(자동 시험용). 오류는 stderr, 종료 코드 1.
#   new_project_gui.ps1 -NoUi -Name MyGame -Parent C:\games [-OpenEditor] [-EditorArgs "--headless --frames 2"]
param(
    [switch]$NoUi,
    [string]$Name = "",
    [string]$Parent = "",
    [switch]$OpenEditor,
    [string]$EditorArgs = ""
)
$ErrorActionPreference = "Stop"
# yunreal_cli 의 출력(한글 경로 포함)은 UTF-8 이다.
try { [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false) } catch { }
$EngineRoot = Split-Path -Parent $PSScriptRoot
$DefaultParent = Split-Path -Parent $EngineRoot
if (-not $DefaultParent) { $DefaultParent = "C:\Project" }

function Find-YunRealCli([string]$Root) {
    $candidates = @(
        (Join-Path $Root "build\windows-msvc-release\apps\yunreal_cli\yunreal_cli.exe"),
        (Join-Path $Root "build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    return $null
}

# 생성에 성공하면 CLI 출력(경고 줄 포함)을 돌려주고, 실패하면 throw.
function New-YunRealProject([string]$ProjectName, [string]$TargetDir) {
    if (-not $ProjectName -or $ProjectName -notmatch '^[A-Za-z0-9_-]+$') {
        throw "프로젝트 이름은 영문·숫자·밑줄(_)·하이픈(-)만 사용할 수 있습니다."
    }
    $cli = Find-YunRealCli $EngineRoot
    if (-not $cli) { throw "yunreal_cli.exe를 찾을 수 없습니다. 먼저 엔진을 빌드해 주세요." }
    # "Stop" 에서 2>&1 은 CLI 의 경고 한 줄(stderr)도 종료 오류로 만든다.
    $ErrorActionPreference = "Continue"
    $output = @(& $cli project new $TargetDir --name $ProjectName --engine-root $EngineRoot 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) { throw "프로젝트 생성에 실패했습니다:`n$($output -join "`n")" }
    return $output
}

# 에디터를 bat·셸 연결·콘솔 창 없이 직접 시작한다. 실행 옵션은 run.ps1 이 정한다(-PrintCommand).
# $WaitMs 안에 0 이 아닌 코드로 끝나면 throw: 조용히 안 열리는 대신 이유를 알린다.
function Start-YunRealEditor([string]$TargetDir, [string[]]$MoreArgs, [int]$WaitMs) {
    $ErrorActionPreference = "Continue"
    $printArgs = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $PSScriptRoot "run.ps1"),
        "-Launch", "editor", "-Project", $TargetDir, "-PrintCommand") + $MoreArgs
    $lines = @(& powershell @printArgs 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) { throw ($lines -join "`n") }
    $command = $lines[-1] | ConvertFrom-Json
    $ErrorActionPreference = "Stop"
    . (Join-Path $PSScriptRoot "vulkan_env.ps1")
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $command.exe
    $psi.Arguments = ($command.args | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $psi.WorkingDirectory = $EngineRoot
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true   # 콘솔만 숨긴다. 에디터 창은 뜬다.
    $process = [System.Diagnostics.Process]::Start($psi)
    if ($process.WaitForExit($WaitMs) -and $process.ExitCode -ne 0) {
        throw "에디터가 바로 종료됐습니다(코드 $($process.ExitCode)). 프로젝트 폴더의 OpenEditor.bat 을 실행하면 오류 내용이 보입니다."
    }
}

if ($NoUi) {
    try {
        if (-not $Parent) { $Parent = $DefaultParent }
        $targetDir = Join-Path $Parent $Name
        New-YunRealProject $Name $targetDir
        if ($OpenEditor) {
            Start-YunRealEditor $targetDir @($EditorArgs -split ' ' | Where-Object { $_ }) -1
            "editor ok"
        }
        exit 0
    } catch {
        [Console]::Error.WriteLine("$_")
        exit 1
    }
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$form = New-Object System.Windows.Forms.Form
$form.Text = "YunReal - 새 게임 프로젝트 만들기"
$form.Size = New-Object System.Drawing.Size(540, 290)
$form.StartPosition = "CenterScreen"
$form.FormBorderStyle = "FixedDialog"
$form.MaximizeBox = $false
$form.MinimizeBox = $false
$form.Font = New-Object System.Drawing.Font("Malgun Gothic", 9.5)

$lblName = New-Object System.Windows.Forms.Label
$lblName.Text = "프로젝트 이름 (영문·숫자·_·-):"
$lblName.Location = New-Object System.Drawing.Point(20, 20)
$lblName.Size = New-Object System.Drawing.Size(480, 22)
$form.Controls.Add($lblName)

$txtName = New-Object System.Windows.Forms.TextBox
$txtName.Text = "MyYunRealGame"
$txtName.Location = New-Object System.Drawing.Point(20, 44)
$txtName.Size = New-Object System.Drawing.Size(480, 26)
$form.Controls.Add($txtName)

$lblLoc = New-Object System.Windows.Forms.Label
$lblLoc.Text = "저장 위치 (상위 폴더):"
$lblLoc.Location = New-Object System.Drawing.Point(20, 82)
$lblLoc.Size = New-Object System.Drawing.Size(480, 22)
$form.Controls.Add($lblLoc)

$txtLoc = New-Object System.Windows.Forms.TextBox
$txtLoc.Text = $DefaultParent
$txtLoc.Location = New-Object System.Drawing.Point(20, 106)
$txtLoc.Size = New-Object System.Drawing.Size(385, 26)
$form.Controls.Add($txtLoc)

$btnBrowse = New-Object System.Windows.Forms.Button
$btnBrowse.Text = "찾아보기..."
$btnBrowse.Location = New-Object System.Drawing.Point(412, 105)
$btnBrowse.Size = New-Object System.Drawing.Size(88, 28)
$form.Controls.Add($btnBrowse)

$lblPreview = New-Object System.Windows.Forms.Label
$lblPreview.ForeColor = [System.Drawing.Color]::DimGray
$lblPreview.Location = New-Object System.Drawing.Point(20, 142)
$lblPreview.Size = New-Object System.Drawing.Size(480, 22)
$form.Controls.Add($lblPreview)

$chkOpen = New-Object System.Windows.Forms.CheckBox
$chkOpen.Text = "생성 완료 후 바로 윤리얼 에디터 열기"
$chkOpen.Checked = $true
$chkOpen.Location = New-Object System.Drawing.Point(20, 174)
$chkOpen.Size = New-Object System.Drawing.Size(360, 24)
$form.Controls.Add($chkOpen)

$btnCreate = New-Object System.Windows.Forms.Button
$btnCreate.Text = "만들기"
$btnCreate.Location = New-Object System.Drawing.Point(312, 208)
$btnCreate.Size = New-Object System.Drawing.Size(90, 32)
$form.Controls.Add($btnCreate)

$btnCancel = New-Object System.Windows.Forms.Button
$btnCancel.Text = "취소"
$btnCancel.Location = New-Object System.Drawing.Point(410, 208)
$btnCancel.Size = New-Object System.Drawing.Size(90, 32)
$form.Controls.Add($btnCancel)

$form.AcceptButton = $btnCreate
$form.CancelButton = $btnCancel

$updatePreview = {
    $n = $txtName.Text.Trim()
    $p = $txtLoc.Text.Trim()
    if ($n -and $p) {
        $lblPreview.Text = "생성 경로: " + (Join-Path $p $n)
    } else {
        $lblPreview.Text = "생성 경로: (이름과 위치를 입력하세요)"
    }
}
$txtName.Add_TextChanged($updatePreview)
$txtLoc.Add_TextChanged($updatePreview)
& $updatePreview

$btnBrowse.Add_Click({
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = "새 YunReal 게임 프로젝트를 생성할 상위 폴더를 선택하세요."
    if (Test-Path $txtLoc.Text) { $dlg.SelectedPath = $txtLoc.Text }
    if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) {
        $txtLoc.Text = $dlg.SelectedPath
    }
})

$btnCancel.Add_Click({ $form.Close() })

$btnCreate.Add_Click({
    $name = $txtName.Text.Trim()
    $parent = $txtLoc.Text.Trim()
    if (-not $parent) {
        [System.Windows.Forms.MessageBox]::Show("저장 위치를 입력하세요.", "입력 오류", "OK", "Warning") | Out-Null
        return
    }
    $targetDir = Join-Path $parent $name
    try {
        $output = @(New-YunRealProject $name $targetDir)
    } catch {
        [System.Windows.Forms.MessageBox]::Show("$_", "생성 실패", "OK", "Error") | Out-Null
        return
    }
    $warnings = @($output | Where-Object { $_ -match '^Warning: ' })
    if ($warnings) {
        [System.Windows.Forms.MessageBox]::Show(($warnings -join "`n"), "확인 필요", "OK", "Warning") | Out-Null
    }
    $script:createdDir = $targetDir
    $script:openAfter = $chkOpen.Checked
    $form.Close()
})

$script:createdDir = ""
$script:openAfter = $false
[void]$form.ShowDialog()

# 에디터는 폼이 닫힌 뒤(클릭 처리기 밖)에서 시작한다.
if ($script:createdDir) {
    if ($script:openAfter) {
        try {
            Start-YunRealEditor $script:createdDir @() 8000
        } catch {
            [System.Windows.Forms.MessageBox]::Show("$_", "에디터 실행 실패", "OK", "Error") | Out-Null
        }
    } else {
        [System.Windows.Forms.MessageBox]::Show(
            "프로젝트가 생성되었습니다:`n$($script:createdDir)`n`n폴더 안의 OpenEditor.bat을 더블클릭하면 에디터가 열립니다.",
            "생성 완료", "OK", "Information"
        ) | Out-Null
    }
}
