# build-ovl-harness.ps1 - builds and runs the offline render harness (ovl-harness.c): WARP device, the real panel drawing code, pictures into -Out. No window, no game, no network.
param([string]$Cc = '', [string]$Out = '')
. "$PSScriptRoot\..\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }; if ($Out -eq '') { $Out = Join-Path $RepoRoot 'logs\harness' }
$here = $PSScriptRoot
Push-Location $here
try {
    $err = Join-Path $env:TEMP 'ovl-harness-build.txt'
    cmd /c "`"$Cc`" -DZAR_DEV -O1 -o ovl-harness.exe ovl-harness.c -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers -Wno-unused-function -Wno-format -ld3d11 -lgdi32 -luuid 2> `"$err`""
    if ($LASTEXITCODE -ne 0) { Get-Content $err | Select-Object -First 30; throw 'ovl-harness build failed' }
    $null = New-Item -ItemType Directory -Force $Out
    .\ovl-harness.exe $Out
    "exit code $LASTEXITCODE"
} finally { Pop-Location }
