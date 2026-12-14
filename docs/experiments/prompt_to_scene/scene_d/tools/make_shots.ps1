# Documentation images only (not part of the scene): converts captures to jpg and tiles comparison sheets
# with .NET System.Drawing, because the engine has no image compositing tool. Recorded as a workaround in LOG_D.md.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/make_shots.ps1
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
$base = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path   # docs/experiments/prompt_to_scene
$out = Join-Path $base "scene_d\out"
$shots = Join-Path $base "shots"
$jpg = [Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { $_.MimeType -eq "image/jpeg" }
$q = New-Object Drawing.Imaging.EncoderParameters 1
$q.Param[0] = New-Object Drawing.Imaging.EncoderParameter ([Drawing.Imaging.Encoder]::Quality), 88L

function Save-Jpg([Drawing.Image]$img, [string]$path) { $img.Save($path, $jpg, $q) }

function Copy-AsJpg([string]$src, [string]$dst) {
    $img = [Drawing.Image]::FromFile($src)
    try { Save-Jpg $img $dst } finally { $img.Dispose() }
}

# tiles: array of @(path, label); cols x rows grid of cell w x h, image fit inside the cell (letterboxed)
function New-Sheet([object[]]$tiles, [int]$cols, [int]$cw, [int]$ch, [string]$dst) {
    $rows = [Math]::Ceiling($tiles.Count / $cols)
    $bmp = New-Object Drawing.Bitmap ($cols * $cw), ($rows * $ch)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.Clear([Drawing.Color]::Black)
    $font = New-Object Drawing.Font "Malgun Gothic", 18, ([Drawing.FontStyle]::Bold)
    $shadow = New-Object Drawing.SolidBrush ([Drawing.Color]::FromArgb(170, 0, 0, 0))
    for ($i = 0; $i -lt $tiles.Count; $i++) {
        $x0 = ($i % $cols) * $cw; $y0 = [Math]::Floor($i / $cols) * $ch
        $img = [Drawing.Image]::FromFile($tiles[$i][0])
        try {
            $s = [Math]::Min($cw / $img.Width, $ch / $img.Height)
            $w = [int]($img.Width * $s); $h = [int]($img.Height * $s)
            $g.DrawImage($img, $x0 + [int](($cw - $w) / 2), $y0 + [int](($ch - $h) / 2), $w, $h)
        } finally { $img.Dispose() }
        $size = $g.MeasureString($tiles[$i][1], $font)
        $g.FillRectangle($shadow, $x0 + 8, $y0 + 8, $size.Width + 8, $size.Height + 4)
        $g.DrawString($tiles[$i][1], $font, [Drawing.Brushes]::White, $x0 + 12, $y0 + 10)
    }
    $g.Dispose()
    try { Save-Jpg $bmp $dst } finally { $bmp.Dispose() }
}

foreach ($n in "close", "player", "lake", "overview", "forest") {
    Copy-AsJpg (Join-Path $out "final_$n\lit.png") (Join-Path $shots "d_final_${n}_1080p.jpg")
}

New-Sheet @(
    @((Join-Path $base "concept\concept_cabin_dusk.jpg"), "시안 (산림청, 퍼블릭 도메인)"),
    @((Join-Path $shots "a_final_close_1080p.jpg"), "A: MCP 직접 조립 (6/14)"),
    @((Join-Path $shots "c_final_close_1080p.jpg"), "C: CC0 스캔 + Python 가공 (9/14)"),
    @((Join-Path $out "final_close\lit.png"), "D: B 카드 + C 스캔, 엔진 가져오기만")
) 2 960 540 (Join-Path $shots "d_compare_concept_A_C_D.jpg")

New-Sheet @(
    @((Join-Path $out "it01_review\lit.png"), "it01: 과노출, 서리 낀 흰 잎"),
    @((Join-Path $out "it02_review\lit.png"), "it02: 흰 안개 덩어리, 밝은 땅"),
    @((Join-Path $out "it03_review\lit.png"), "it03: 안개·하층 밀도 조정, 아직 어두움"),
    @((Join-Path $out "it04_review\lit.png"), "it04(최종): 노출 -0.25, 판자 기본색 밝게")
) 2 960 540 (Join-Path $shots "d_iterations.jpg")

$ww = Join-Path $out "window_walk"
New-Sheet @(
    @((Join-Path $ww "0_start.png"), "창 모드 시작 (-1, -1.9)"),
    @((Join-Path $ww "1_after_w.png"), "W 3초 -> (5.68, -1.32)"),
    @((Join-Path $ww "2_after_d.png"), "D 1.5초 -> (5.39, 2.01)"),
    @((Join-Path $ww "3_after_s.png"), "S 1.5초 -> (2.07, 1.72)"),
    @((Join-Path $ww "4_after_a.png"), "A 1.5초 -> (2.37, -1.68)"),
    @((Join-Path $ww "5_turn_e_then_w.png"), "E 회전 + W -> (1.74, 3.82)")
) 3 640 360 (Join-Path $shots "d_window_wasd.jpg")
Get-ChildItem $shots -Filter "d_*.jpg" | ForEach-Object { "{0} {1:N0} KB" -f $_.Name, ($_.Length / 1KB) }
