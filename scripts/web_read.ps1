<#
.SYNOPSIS
  웹 자료(URL)를 Markdown/텍스트로 읽어 표준 출력으로 내보냅니다. (외부 설치 불필요)

.DESCRIPTION
  WebFetch가 막히거나 JS 렌더링/위키 편집 화면만 돌아오는 경우를 위한 우회 리더입니다.
  -Method Auto(기본)는 URL 종류에 맞는 방법을 순서대로 시도하고 처음 성공한 결과를 출력합니다.

    gh      github.com / raw.githubusercontent.com 파일·저장소 : gh api(raw)로 원문 직접 읽기
    jina    https://r.jina.ai/<URL> (공개 변환 서비스, 서버 쪽에서 렌더링)
    direct  Invoke-WebRequest + 간단 HTML->텍스트 변환
    wayback web.archive.org 최신 스냅샷 (위 방법이 모두 실패했을 때만 Auto가 시도)
    wiki    github.com/<owner>/<repo>/wiki[/<페이지>] 를 <repo>.wiki.git 얕은 클론으로 읽기 (git 필요)

  안전: http/https URL만 허용합니다. 응답은 데이터일 뿐이며 실행하지 않습니다.
  비공개 정보 주의: jina/wayback 방법은 URL을 제3자 서비스에 보냅니다. 비공개 URL에는 -Method direct 또는 gh만 쓰십시오.

.PARAMETER Url
  읽을 http/https URL.

.PARAMETER Method
  Auto | gh | jina | direct | wayback | wiki

.PARAMETER MaxChars
  출력 최대 글자 수(0 = 제한 없음). 기본 200000.

.PARAMETER TimeoutSec
  방법별 네트워크 제한 시간(초). 기본 40.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts/web_read.ps1 https://github.com/ocornut/imgui_test_engine/blob/main/imgui_test_engine/imgui_te_context.cpp
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts/web_read.ps1 https://wiki.libsdl.org/SDL3/SDL_StartTextInput -Method jina
.EXAMPLE
  powershell -ExecutionPolicy Bypass -File scripts/web_read.ps1 https://github.com/ocornut/imgui/wiki/Useful-Extensions -Method wiki
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$Url,
    [ValidateSet('Auto', 'gh', 'jina', 'direct', 'wayback', 'wiki')][string]$Method = 'Auto',
    [int]$MaxChars = 200000,
    [int]$TimeoutSec = 40
)

$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

# 입력 검증: http/https 절대 URL만
$uri = $null
if (-not [Uri]::TryCreate($Url, [UriKind]::Absolute, [ref]$uri) -or $uri.Scheme -notin @('http', 'https')) {
    throw "http/https URL만 허용합니다: $Url"
}

function Get-Http([string]$u) {
    # 응답 본문을 UTF-8 문자열로 반환 (Windows PowerShell 5.1은 charset 누락 시 Latin1로 읽으므로 바이트로 직접 디코딩)
    $r = Invoke-WebRequest -Uri $u -UseBasicParsing -TimeoutSec $TimeoutSec -Headers @{ 'User-Agent' = 'web_read.ps1' }
    $ms = New-Object System.IO.MemoryStream
    $r.RawContentStream.CopyTo($ms)
    [Text.Encoding]::UTF8.GetString($ms.ToArray())
}

function ConvertFrom-HtmlSimple([string]$html) {
    $t = [regex]::Replace($html, '(?is)<(script|style|noscript|svg|head)\b.*?</\1>', '')
    $t = [regex]::Replace($t, '(?i)<br\s*/?>|</(p|div|li|tr|h[1-6]|pre|table|section|article)>', "`n")
    $t = [regex]::Replace($t, '(?i)<li\b[^>]*>', '- ')
    $t = [regex]::Replace($t, '(?s)<[^>]+>', '')
    $t = [System.Net.WebUtility]::HtmlDecode($t)
    $t = [regex]::Replace($t, '[ \t]+\n', "`n")
    [regex]::Replace($t, '\n{3,}', "`n`n").Trim()
}

function Read-ByGh {
    # blob/raw URL -> gh api contents (raw). 형식: github.com/<o>/<r>/blob/<ref>/<path>, raw.githubusercontent.com/<o>/<r>/<ref>/<path>
    if (-not (Get-Command gh -ErrorAction SilentlyContinue)) { throw 'gh CLI 없음' }
    $p = $uri.AbsolutePath.Trim('/').Split('/')
    if ($uri.Host -eq 'raw.githubusercontent.com' -and $p.Count -ge 4) {
        $o, $r, $ref = $p[0], $p[1], $p[2]; $path = ($p[3..($p.Count - 1)] -join '/')
    } elseif ($uri.Host -eq 'github.com' -and $p.Count -ge 5 -and $p[2] -in @('blob', 'raw')) {
        $o, $r, $ref = $p[0], $p[1], $p[3]; $path = ($p[4..($p.Count - 1)] -join '/')
    } elseif ($uri.Host -eq 'github.com' -and $p.Count -eq 2) {
        # 저장소 루트 -> README
        $out = & gh api "repos/$($p[0])/$($p[1])/readme" -H 'Accept: application/vnd.github.raw'
        if ($LASTEXITCODE -ne 0) { throw 'gh readme 실패' }
        return ($out -join "`n")
    } else { throw 'gh: 지원하지 않는 GitHub URL 형태(blob/raw/저장소 루트만)' }
    $out = & gh api "repos/$o/$r/contents/${path}?ref=$ref" -H 'Accept: application/vnd.github.raw'
    if ($LASTEXITCODE -ne 0) { throw "gh api 실패: $o/$r/$path@$ref" }
    $out -join "`n"
}

function Read-ByJina {
    $t = Get-Http ('https://r.jina.ai/' + $Url)
    # Jina는 대상 오류를 본문 Warning 줄로 알림(HTTP는 200)
    if ($t -match 'Warning: Target URL returned error (4|5)\d\d') { throw ('jina: 대상 오류 - ' + $Matches[0]) }
    $t
}

function Read-ByDirect { ConvertFrom-HtmlSimple (Get-Http $Url) }

function Read-ByWayback {
    $api = 'https://archive.org/wayback/available?url=' + [Uri]::EscapeDataString($Url)
    $j = (Get-Http $api) | ConvertFrom-Json
    $snap = $j.archived_snapshots.closest
    if (-not $snap -or -not $snap.available) { throw 'wayback: 스냅샷 없음' }
    # id_ 접미사 = 원본 그대로(웨이백 툴바 제외)
    $raw = $snap.url -replace '/web/(\d+)/', '/web/$1id_/'
    "<!-- wayback 스냅샷 $($snap.timestamp) -->`n" + (ConvertFrom-HtmlSimple (Get-Http $raw))
}

function Read-ByWiki {
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) { throw 'git 없음' }
    $p = $uri.AbsolutePath.Trim('/').Split('/')
    if ($uri.Host -ne 'github.com' -or $p.Count -lt 3 -or $p[2] -ne 'wiki') { throw 'wiki: github.com/<o>/<r>/wiki[/<페이지>] 형태만 지원' }
    $dir = Join-Path ([IO.Path]::GetTempPath()) ("webread_wiki_{0}_{1}" -f $p[0], $p[1])
    if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
    & git clone --depth 1 -q "https://github.com/$($p[0])/$($p[1]).wiki.git" $dir 2>$null
    if ($LASTEXITCODE -ne 0) { throw 'wiki 클론 실패(위키가 없거나 비공개)' }
    $page = if ($p.Count -ge 4) { [Uri]::UnescapeDataString($p[3]) } else { 'Home' }
    $f = Get-ChildItem $dir -File | Where-Object { $_.BaseName -eq $page -and $_.Extension -in '.md', '.mediawiki', '.textile', '.rdoc', '.org', '.asciidoc' } | Select-Object -First 1
    if (-not $f) { throw "wiki: 페이지 '$page' 없음. 파일: " + ((Get-ChildItem $dir -File | ForEach-Object Name) -join ', ') }
    [IO.File]::ReadAllText($f.FullName, [Text.Encoding]::UTF8)
}

$order = switch ($Method) {
    'Auto' {
        if ($uri.Host -in @('github.com', 'raw.githubusercontent.com')) {
            $isWiki = $uri.Host -eq 'github.com' -and $uri.AbsolutePath -match '^/[^/]+/[^/]+/wiki(/|$)'
            if ($isWiki) { @('wiki', 'jina', 'direct', 'wayback') } else { @('gh', 'jina', 'direct', 'wayback') }
        } else { @('jina', 'direct', 'wayback') }
    }
    default { @($Method) }
}

$errors = @()
foreach ($m in $order) {
    try {
        $text = switch ($m) {
            'gh' { Read-ByGh } 'jina' { Read-ByJina } 'direct' { Read-ByDirect }
            'wayback' { Read-ByWayback } 'wiki' { Read-ByWiki }
        }
        if ([string]::IsNullOrWhiteSpace($text)) { throw '빈 응답' }
        [Console]::Error.WriteLine("[web_read] 성공: $m ($($text.Length)자)")
        if ($MaxChars -gt 0 -and $text.Length -gt $MaxChars) {
            $text = $text.Substring(0, $MaxChars) + "`n`n[web_read] ... $MaxChars 자에서 잘림"
        }
        $text
        exit 0
    } catch {
        $errors += "${m}: $($_.Exception.Message)"
    }
}
[Console]::Error.WriteLine('[web_read] 모든 방법 실패:')
$errors | ForEach-Object { [Console]::Error.WriteLine("  - $_") }
exit 1
