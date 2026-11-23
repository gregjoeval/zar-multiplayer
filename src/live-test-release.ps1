# live-test-release.ps1 (mod 21.1, development only): a small live check of the RELEASE build (<repo>\out\build, made by src\build.ps1 WITHOUT -Dev, the DLL players get). It needs NO development switch:
# every setting comes from the zar.ini of the throwaway copy, never from the environment.
#   1  string scan of the release DLL (ASCII + UTF-16): none of the development switch names is in it
#   2  an instance with role = menu: the mod reaches its ready lines (menu idle, panel drawn), no exception, no listener, and NO debug pipe exists
#   3  the same with the environment variables ZAR_TEST_CONTROL=1 and ZAR_STEAM_FAKE set for that process: the release build ignores them (no pipe, no TESTCTL / FAKE line)
#   4  an instance with role = off: the mod stays inert (one line in zar-multiplayer-off.txt, no log of its own, no pipe, no listener, no title tag)
#   5  no log of the run contains the user name or a user-profile path
# Runs ONLY from the throwaway copy <repo>\gc (copied from the game copy, which is never modified); the copy is deleted afterwards. Only the PIDs this script started are stopped.
param([switch]$KeepCopy)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $build = $ReleaseBuildDir
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes are running: not starting anything (never touching them)' }
if (-not (Test-Path (Join-Path $build 'zar-multiplayer.dll'))) { throw 'build the RELEASE DLLs first: src\build.ps1 (<repo>\out\build)' }
if (Test-Path $gc) { throw "$gc exists already" }
Get-ChildItem Env: | ? { $_.Name -like 'ZAR_*' } | % { Remove-Item "Env:$($_.Name)" }       # nothing from the environment: the settings come from zar.ini only
robocopy $GameCopy $gc /E /NFL /NDL /NJH /NJS /NP | Out-Null
if (-not (Test-Path (Join-Path $gc 'zombies-arent-real.exe'))) { throw 'throwaway copy failed' }
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod = Join-Path $gc 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll') -Force
$modLogs = Join-Path $mod 'logs'; if (Test-Path $modLogs) { Remove-Item $modLogs -Recurse -Force }
. "$PSScriptRoot\live-lib24.ps1"
$pass = 0; $fail = 0; function Ok([bool]$c, [string]$m) { if ($c) { $script:pass++; Say "  PASS  $m" } else { $script:fail++; Say "  FAIL  $m" } }
function Set-Ini([string]$text) { Set-Content (Join-Path $mod 'zar.ini') $text -Encoding ascii }
function Rel-Start([hashtable]$env2 = @{}) {      # starts the game exe of the throwaway copy with NO argument; $env2 is only for the 'ignored environment' check
    $pre = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | % { $_.Id })
    foreach ($k in $env2.Keys) { [Environment]::SetEnvironmentVariable($k, [string]$env2[$k], 'Process') }
    try { $p = Start-Process -FilePath (Join-Path $gc 'zombies-arent-real.exe') -WorkingDirectory $gc -PassThru } finally { foreach ($k in $env2.Keys) { [Environment]::SetEnvironmentVariable($k, $null, 'Process') } }
    Start-Sleep -Milliseconds 800
    foreach ($q in @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $pre -notcontains $_.Id })) { if ($q.Path -notlike "$gc*") { throw "PID $($q.Id) not from the throwaway copy: $($q.Path)" } }
    $script:mine.Add($p.Id); $script:started[$p.Id] = $p.StartTime.ToUniversalTime()
    Say "  started PID $($p.Id) from the throwaway copy; environment overrides for this process: $(if ($env2.Count) { ($env2.Keys | % { "$_=$($env2[$_])" }) -join ' ' } else { 'none' })"
    if (-not (Wait-Window $p.Id 90)) { throw "no window for $($p.Id)" }; Start-Sleep -Seconds 4; Press-Enter $p.Id; Start-Sleep -Seconds 10
    return $p.Id
}
function Pipes([int]$id) { @([IO.Directory]::GetFiles('\\.\pipe\') | ? { $_ -like '*zar-multiplayer-test*' }) }
function Listeners([int]$id) { @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue) }
function Own-Log([int]$id) { $f = Join-Path $modLogs "zar-multiplayer-$id.log"; if (Test-Path $f) { return ((Get-Content $f) -join "`n") } return '' }
$saved = Join-Path $root 'logs\live-release'; $null = New-Item -ItemType Directory -Force $saved
Say "=== live-test-release $(Get-Date -Format s) (RELEASE build $build, throwaway copy, settings from zar.ini only) ==="
try {
    Say '--- 1: the release DLL does not contain any development switch ---'
    $names = 'ZAR_STEAM_FAKE', 'ZAR_STEAM_NO_OVERLAY', 'ZAR_FORCE_VERSION_FAIL', 'ZAR_LAT_DEBUG_DELAY', 'ZAR_CURSOR_SELFTEST', 'ZAR_MSG_SELFTEST', 'ZAR_FORCE_OVERLAY_FAIL', 'ZAR_FORCE_PROTO', 'ZAR_TEST_CONTROL', 'ZAR_NO_PERSIST', 'ZAR_PANEL_PORT', 'zar-multiplayer-test', 'TESTCTL', 'FAKE STEAM'
    $bytes = [IO.File]::ReadAllBytes((Join-Path $build 'zar-multiplayer.dll')); $a = [Text.Encoding]::GetEncoding(28591).GetString($bytes); $u0 = [Text.Encoding]::Unicode.GetString($bytes); $u1 = [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1)
    $hits = @($names | ? { $a.Contains($_) -or $u0.Contains($_) -or $u1.Contains($_) })
    Ok ($hits.Count -eq 0) "none of $($names.Count) development names is in the release DLL (ASCII + UTF-16)$(if ($hits.Count) { ': ' + ($hits -join ', ') })"
    Ok ($a.Contains('ZAR_ROLE') -and $a.Contains('ZAR_KEY')) 'sanity: the documented settings (ZAR_ROLE, ZAR_KEY ...) are still there'

    Say '--- 2: role = menu from zar.ini ---'
    Set-Ini "role = menu`r`n"
    $M = Rel-Start; $log = Own-Log $M
    Ok ($log -match 'role=menu\(ini\)') '(2) the log says role=menu came from the ini'
    Ok ($log -match 'MENU idle: role = menu, game code verified') '(2) ready line: MENU idle: game code verified, hooks installed'
    Ok ($log -match 'OVL first frame drawn') '(2) ready line: the panel drew its first frame'
    Ok ($log -notmatch 'EXCEPTION|differs from the build|INACTIVE|DISABLED|REFUSED') '(2) no exception / inactive / disabled / refused line'
    Ok ((Pipes $M).Count -eq 0) '(2) no debug pipe exists (\\.\pipe\zar-multiplayer-test-*)'
    Ok ($log -notmatch 'TESTCTL') '(2) the log has no TESTCTL line'
    Ok ((Listeners $M).Count -eq 0) '(2) idle: no listening socket'
    $t = Title $M; Ok ($t -notmatch 'DEV|FAKE') "(2) window title: $t"
    Copy-Item (Join-Path $modLogs "zar-multiplayer-$M.log") (Join-Path $saved 'release-menu.log') -Force -ErrorAction SilentlyContinue
    Stop-Mine $M; Start-Sleep -Seconds 2

    Say '--- 3: development environment variables are ignored by the release build ---'
    $E = Rel-Start @{ ZAR_TEST_CONTROL = '1'; ZAR_STEAM_FAKE = '29901:0'; ZAR_FORCE_VERSION_FAIL = '1'; ZAR_PANEL_PORT = '29999' }; $log = Own-Log $E
    Ok ($log -match 'MENU idle: role = menu, game code verified') '(3) still reaches MENU idle (ZAR_FORCE_VERSION_FAIL is not read)'
    Ok ((Pipes $E).Count -eq 0 -and $log -notmatch 'TESTCTL') '(3) ZAR_TEST_CONTROL=1 creates no pipe'
    Ok ($log -notmatch 'FAKE STEAM|fake Steam') '(3) ZAR_STEAM_FAKE does nothing'
    Ok ((Listeners $E).Count -eq 0) '(3) no listening socket'
    Copy-Item (Join-Path $modLogs "zar-multiplayer-$E.log") (Join-Path $saved 'release-menu-env-ignored.log') -Force -ErrorAction SilentlyContinue
    Stop-Mine $E; Start-Sleep -Seconds 2

    Say '--- 4: role = off from zar.ini ---'
    Set-Ini "role = off`r`n"
    $O = Rel-Start
    $offF = Join-Path $modLogs 'zar-multiplayer-off.txt'; $off = if (Test-Path $offF) { (Get-Content $offF) -join "`n" } else { '' }
    Ok ($off -match 'role = off' -and $off -match 'nothing is hooked') '(4) zar-multiplayer-off.txt: role = off, nothing hooked'
    Ok (-not (Test-Path (Join-Path $modLogs "zar-multiplayer-$O.log")) -and -not (Test-Path (Join-Path $modLogs "zar-steam-observe-$O.log"))) '(4) no log file of its own (the mod does nothing else)'
    Ok ((Pipes $O).Count -eq 0) '(4) no debug pipe'
    Ok ((Listeners $O).Count -eq 0) '(4) no listening socket'
    $t = Title $O; Ok ($t -and $t -notmatch '\[') "(4) window title without a mod tag: $t"
    Copy-Item $offF (Join-Path $saved 'release-off.txt') -Force -ErrorAction SilentlyContinue
    Stop-Mine $O; Start-Sleep -Seconds 2

    Say '--- 5: privacy of everything the run wrote ---'
    $all = @(Get-ChildItem $modLogs -File -Recurse -ErrorAction SilentlyContinue); $bad = 0
    foreach ($f in $all) { $s = [IO.File]::ReadAllText($f.FullName); if ($s -match [regex]::Escape($env:USERNAME) -or $s -match '(?i)[a-z]:\\Users\\') { $bad++; Say "      user name / profile path in $($f.Name)" } }
    Ok ($all.Count -gt 0 -and $bad -eq 0) "no user name and no user-profile path in any of the $($all.Count) log files"
}
finally {
    Stop-All
    Start-Sleep -Seconds 2
    Say "=== RESULT: $pass passed, $fail failed ==="
    $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); Say "game processes still running from the throwaway copy: $($left.Count)"
    if (-not $KeepCopy) { if ($left.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } else { Say "NOT deleting $gc : processes still running" } }
}
exit $(if ($fail) { 1 } else { 0 })
