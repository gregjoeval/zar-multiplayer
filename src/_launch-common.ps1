# Development launcher (stage 9): starts the game COPY's exe directly with NO command-line arguments. The loader dbghelp.dll in the copy loads mods\zar-multiplayer\zar-multiplayer.dll, which
# reads mods\zar-multiplayer\zar.ini; the settings given here are passed as ZAR_* environment variables to the launched process only (so several instances can share one game folder).
# Paths: the game copy is %ZAR_GAME_COPY% (default <repo>\game-copy), see _paths.ps1. The game is NOT auto-closed. Started PIDs are appended to <repo>\logs\last-run-pids.txt (the log folder is ignored by git).
param([string[]]$GameArgs = @(), [string]$Role = '', [string]$Label = '', [string]$Key = '', [string]$HostAddr = '', [string]$Bind = '', [int]$GamePort = 0,
      [string]$LogDir = '', [int]$DebugLog = 0, [string]$Link = '', [int]$Pool3 = -1, [int]$Plan3 = -1, [int]$Strict = -1, [int]$Cursors = -1, [int]$CursorSelftest = -1, [hashtable]$ExtraEnv = @{})
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot
$gameDir = $GameCopy
$exe = Join-Path $gameDir 'zombies-arent-real.exe'
if ($LogDir -eq '') { $LogDir = Join-Path $root 'logs' }
$null = New-Item -ItemType Directory -Force $LogDir
$pre = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ForEach-Object { $_.Id })
"Existing game PIDs (never touched): $($pre -join ', ')"
$map = @{ ZAR_ROLE = $Role; ZAR_LABEL = $Label; ZAR_KEY = $Key; ZAR_HOST = $HostAddr; ZAR_BIND = $Bind; ZAR_LOG_DIR = $LogDir; ZAR_LINK = $Link
          ZAR_GAME_PORT = $(if ($GamePort -gt 0) { "$GamePort" } else { '' })
          ZAR_DEBUG = $(if ($DebugLog -eq 1) { '1' } else { '' }); ZAR_POOL3 = $(if ($Pool3 -ge 0) { "$Pool3" } else { '' }); ZAR_PLAN3 = $(if ($Plan3 -ge 0) { "$Plan3" } else { '' }); ZAR_POOL3_STRICT = $(if ($Strict -ge 0) { "$Strict" } else { '' })
          ZAR_CURSORS = $(if ($Cursors -ge 0) { "$Cursors" } else { '' }); ZAR_CURSOR_SELFTEST = $(if ($CursorSelftest -eq 1) { '1' } else { '' }) }
foreach ($k in $ExtraEnv.Keys) { $map[$k] = [string]$ExtraEnv[$k] }   # development switches (e.g. ZAR_FORCE_VERSION_FAIL, ZAR_SOLO_FALLBACK)
$old = @{}; foreach ($n in $map.Keys) { $old[$n] = [Environment]::GetEnvironmentVariable($n, 'Process') }
try {
    foreach ($n in $map.Keys) { $v = $map[$n]; if ($v -ne '' -and $null -ne $v) { [Environment]::SetEnvironmentVariable($n, $v, 'Process') } else { [Environment]::SetEnvironmentVariable($n, $null, 'Process') } }
    if ($GameArgs.Count -gt 0) { $p = Start-Process -FilePath $exe -ArgumentList $GameArgs -WorkingDirectory $gameDir -PassThru } else { $p = Start-Process -FilePath $exe -WorkingDirectory $gameDir -PassThru }
} finally { foreach ($n in $map.Keys) { [Environment]::SetEnvironmentVariable($n, $old[$n], 'Process') } }
"started PID $($p.Id) role='$Role' label='$Label' args='$($GameArgs -join ' ')'"
Add-Content -Path (Join-Path $LogDir 'last-run-pids.txt') -Value "$($p.Id)"
Start-Sleep 5
$new = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | Where-Object { $pre -notcontains $_.Id })
foreach ($q in $new) {
    "new PID $($q.Id): $($q.Path)"
    if ($q.Path -like '*Program Files (x86)\Steam*') { Write-Warning "PID $($q.Id) runs from the Steam install! Stop-Process -Id $($q.Id) (you started it) and stop launching." }
}
