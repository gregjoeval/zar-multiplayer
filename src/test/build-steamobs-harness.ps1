# build-steamobs-harness.ps1 - builds and runs the offline wrapper harness (steamobs-harness.c): a synthetic PE image with the 19 steam_api64.dll import slots; no game, no Steam, no network.
param([string]$Cc = '', [switch]$NoRun)
. "$PSScriptRoot\..\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }
$here = $PSScriptRoot
Push-Location $here
try {
    & $Cc -DZAR_DEV -O1 -g0 -o steamobs-harness.exe steamobs-harness.c -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers -Wno-unused-function -Wno-format -lws2_32 -lwinmm
    if ($LASTEXITCODE -ne 0) { throw 'steamobs harness build failed' }
    if (-not $NoRun) { .\steamobs-harness.exe; "exit code $LASTEXITCODE" }
} finally { Pop-Location }
