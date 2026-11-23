# build-steamnet-harness.ps1 - builds and runs the offline Steam-mode harness (steamnet-harness.c): real tunnel core + real front door / session logic over a fake Steam. No game, no Steam, loopback only.
param([string]$Cc = '', [switch]$NoRun, [string[]]$RunArgs = @())
. "$PSScriptRoot\..\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }
$here = $PSScriptRoot
Push-Location $here
try {
    & $Cc -DZAR_DEV -O1 -g0 -o steamnet-harness.exe steamnet-harness.c -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers -Wno-unused-function -Wno-format -lws2_32 -lwinmm
    if ($LASTEXITCODE -ne 0) { throw 'steamnet harness build failed' }
    if (-not $NoRun) { .\steamnet-harness.exe @RunArgs; "exit code $LASTEXITCODE" }
} finally { Pop-Location }
