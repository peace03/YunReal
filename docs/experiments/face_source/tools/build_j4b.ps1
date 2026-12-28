# Builds dump_j4b.exe (engine J-4b sculpt + eyeball fit) in the work folder; the engine itself is not built. build_j4b.ps1 -Work <folder>
param([Parameter(Mandatory)][string]$Work)
$ErrorActionPreference = 'Stop'
$r = (Resolve-Path "$PSScriptRoot\..\..\..\..").Path; $c = "$env:LOCALAPPDATA\YunReal\cpm-cache"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$glm = (Get-ChildItem "$c\glm" -Directory | Select-Object -First 1).FullName
$gz = (Get-ChildItem "$c\glaze" -Directory | Select-Object -First 1).FullName + '\include'
$src = @("$PSScriptRoot\dump_j4b.cpp", "$r\engine\animation\src\skin_look.cpp") + (Get-ChildItem "$r\engine\facial\src\face_*.cpp", "$r\engine\facial\src\blendshape*.cpp").FullName
$defs = (Select-String -Path "$r\CMakeLists.txt", "$r\cmake\*.cmake" -Pattern 'GLM_\w+' -AllMatches | ForEach-Object { $_.Matches.Value } | Sort-Object -Unique | Where-Object { $_ -notmatch 'SOURCE|BINARY' })
$inc = @("$r\engine\core\include", "$r\engine\facial\include", "$r\engine\facial\src", "$r\engine\animation\include", $glm, $gz)
New-Item -ItemType Directory -Force "$Work\obj" | Out-Null
$a = @('/nologo', '/std:c++latest', '/Zc:preprocessor', '/permissive-', '/EHsc', '/O2', '/MP', '/utf-8') + ($defs | ForEach-Object { "/D$_" }) + ($inc | ForEach-Object { "/I`"$_`"" }) + ($src | ForEach-Object { "`"$_`"" }) + @('/Foobj\', '/Fe:dump_j4b.exe')
[IO.File]::WriteAllLines("$Work\cl.rsp", $a)
cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul && cd /d `"$Work`" && cl @cl.rsp"
exit $LASTEXITCODE
