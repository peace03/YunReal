# Path D: downloads the Poly Haven CC0 files listed in assets.urls.txt (or -List assets_d4.urls.txt) into _dl/ and checks each md5
# (the md5 Poly Haven publishes). assets.lock.txt adds size and sha256. Existing files with a matching md5 are kept.
#   powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/fetch_assets.ps1 [-List assets_d4.urls.txt] [-Dir <folder with the list; _dl/ goes there>]
param([string]$List = "assets.urls.txt", [string]$Dir = "")
$ErrorActionPreference = "Stop"
if ($Dir) { Set-Location $Dir } else { Set-Location (Join-Path $PSScriptRoot "..") }
$bad = 0
foreach ($line in Get-Content $List) {
    if (-not $line.Trim()) { continue }
    $rel, $url, $md5 = $line -split "\s+"
    $dst = Join-Path "_dl" $rel
    if ((Test-Path $dst) -and (Get-FileHash $dst -Algorithm MD5).Hash -eq $md5.ToUpper()) { continue }
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
    & curl.exe -sS -L --fail -o $dst $url
    if ($LASTEXITCODE -ne 0) { throw "download failed: $url" }
    if ((Get-FileHash $dst -Algorithm MD5).Hash -ne $md5.ToUpper()) { Write-Host "md5 mismatch: $rel"; $bad++ }
}
if ($bad -gt 0) { throw "$bad file(s) failed md5" }
Write-Host "all files present, md5 ok"
