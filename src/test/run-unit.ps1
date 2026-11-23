# run-unit.ps1 - builds and runs the offline unit tests (test.c, all .inc files) from THIS folder, plus the loop-back stub harness. No game, no network.
# The captured stage-3 session (a game log, socket 2688) is the input of the relay passthrough tests; it is only read. It is NOT part of this repository: give its path in -CaptureLog or the environment variable ZAR_CAPTURE_LOG.
param([string]$Cc = '', [switch]$NoHarness, [string]$CaptureLog = $env:ZAR_CAPTURE_LOG)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot; . "$here\..\_paths.ps1"; if ($Cc -eq '') { $Cc = $DefaultCc }
Push-Location $here
try {
    & $Cc -DZAR_DEV -O1 -g0 -o test.exe test.c -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers -Wno-unused-function -Wno-format 2>&1 | Select-Object -First 40
    if ($LASTEXITCODE -ne 0) { throw 'unit test build failed' }
    if (-not $CaptureLog) { throw 'no capture log: pass -CaptureLog <path> or set ZAR_CAPTURE_LOG (the stage-3 session log, not part of the repository)' }
    $log = $CaptureLog
    .\test.exe $log 2688 | Tee-Object -FilePath relay-test-log.txt | Select-Object -Last 6
    $rc = $LASTEXITCODE
    "unit tests exit code $rc"
    if (-not $NoHarness) { & "$here\build-harness.ps1" -Cc $Cc 2>&1 | Select-Object -Last 8 }
} finally { Pop-Location }
