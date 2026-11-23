# Development only: starts ONE game instance from the game COPY with ZAR_ROLE=steam-observe (environment of that process only; zar.ini stays role = off), lets it run for -Seconds at the
# start screen (no UI is driven), then stops ONLY the process started here (verified to run from the copy). Existing game processes are never touched. The observer log goes to -LogDir.
param([int]$Seconds = 30, [string]$LogDir = '', [string]$Role = 'steam-observe')
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot
$gameDir = $GameCopy; $exe = Join-Path $gameDir 'zombies-arent-real.exe'
if ($LogDir -eq '') { $LogDir = Join-Path $root 'logs\live' }
$null = New-Item -ItemType Directory -Force $LogDir
$pre = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ForEach-Object { $_.Id })
"Existing game PIDs (never touched): $($pre -join ', ')"
$old = @{}; foreach ($n in 'ZAR_ROLE', 'ZAR_LOG_DIR') { $old[$n] = [Environment]::GetEnvironmentVariable($n, 'Process') }
try { [Environment]::SetEnvironmentVariable('ZAR_ROLE', $Role, 'Process'); [Environment]::SetEnvironmentVariable('ZAR_LOG_DIR', $LogDir, 'Process')
      $p = Start-Process -FilePath $exe -WorkingDirectory $gameDir -PassThru
} finally { foreach ($n in $old.Keys) { [Environment]::SetEnvironmentVariable($n, $old[$n], 'Process') } }
"started PID $($p.Id) role='$Role'"
Add-Content -Path (Join-Path $root 'logs\last-run-pids.txt') -Value "$($p.Id)"
try {
    Start-Sleep 3
    $q = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if ($q) { "PID $($q.Id) runs from: $($q.Path)"; if (-not ($q.Path -like "$gameDir*")) { Write-Warning 'not from the copy: stopping it'; Stop-Process -Id $p.Id -Force; return } }
    Start-Sleep ($Seconds - 3)
    $q = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if ($q) { "still running after $Seconds s (responding: $($q.Responding))" } else { "PROCESS HAS EXITED on its own (exit code $($p.ExitCode))" }
} finally {
    $q = Get-Process -Id $p.Id -ErrorAction SilentlyContinue
    if ($q -and $q.Path -like "$gameDir*") { $null = $q.CloseMainWindow(); Start-Sleep 3; $q = Get-Process -Id $p.Id -ErrorAction SilentlyContinue; if ($q) { Stop-Process -Id $p.Id -Force; "stopped PID $($p.Id) (forced)" } else { "PID $($p.Id) closed cleanly" } }
    $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | Where-Object { $pre -notcontains $_.Id })
    "game processes of mine left running: $($left.Count)"
}
