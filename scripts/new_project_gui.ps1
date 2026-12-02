# YunReal 새 게임 프로젝트 생성 GUI (NewProject.bat에서 실행)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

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
    if (-not $name -or $name -notmatch '^[A-Za-z0-9_-]+$') {
        [System.Windows.Forms.MessageBox]::Show(
            "프로젝트 이름은 영문·숫자·밑줄(_)·하이픈(-)만 사용할 수 있습니다.",
            "입력 오류", "OK", "Warning"
        ) | Out-Null
        return
    }
    if (-not $parent) {
        [System.Windows.Forms.MessageBox]::Show("저장 위치를 입력하세요.", "입력 오류", "OK", "Warning") | Out-Null
        return
    }
    $cli = Find-YunRealCli $EngineRoot
    if (-not $cli) {
        [System.Windows.Forms.MessageBox]::Show(
            "yunreal_cli.exe를 찾을 수 없습니다. 먼저 엔진을 빌드해 주세요.",
            "빌드 필요", "OK", "Error"
        ) | Out-Null
        return
    }

    $targetDir = Join-Path $parent $name
    $output = & $cli project new $targetDir --name $name --engine-root $EngineRoot 2>&1
    if ($LASTEXITCODE -ne 0) {
        [System.Windows.Forms.MessageBox]::Show(
            "프로젝트 생성에 실패했습니다:`n$($output -join "`n")",
            "생성 실패", "OK", "Error"
        ) | Out-Null
        return
    }

    $openEditor = $chkOpen.Checked
    $editorBat = Join-Path $targetDir "OpenEditor.bat"
    $form.Close()

    if ($openEditor -and (Test-Path $editorBat)) {
        Start-Process -FilePath $editorBat -WorkingDirectory $targetDir
    } else {
        [System.Windows.Forms.MessageBox]::Show(
            "프로젝트가 생성되었습니다:`n$targetDir`n`n폴더 안의 OpenEditor.bat을 더블클릭하면 에디터가 열립니다.",
            "생성 완료", "OK", "Information"
        ) | Out-Null
    }
})

[void]$form.ShowDialog()
