# build-harness.ps1 - builds and runs the stand-alone loop-back harness (stub-harness.c) with MinHook. No game, no network: it only executes synthetic code in its own process.
param([string]$Cc = '')
. "$PSScriptRoot\..\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }
$here = $PSScriptRoot; $src = Split-Path $here -Parent; $mh = Join-Path $src 'minhook'
Push-Location $here
try {
    & $Cc -DZAR_DEV -O2 -o stub-harness.exe stub-harness.c "$mh\src\buffer.c" "$mh\src\hook.c" "$mh\src\trampoline.c" "$mh\src\hde\hde64.c" "-I$mh\include" -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers -Wno-unused-function
    if ($LASTEXITCODE -ne 0) { throw 'harness build failed' }
    .\stub-harness.exe
    "exit code $LASTEXITCODE"
} finally { Pop-Location }
