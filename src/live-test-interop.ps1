# live-test-interop.ps1 (mod 21.1, development only): DIRECT-mode interoperability of the previous release (21.0) and this version (21.1, the DEVELOPMENT build), loop-back only, REAL game windows.
#   A  host 21.0 + guest 21.1     B  host 21.1 + guest 21.0       each: the guest joins (password check included), the host sees 2 players, the guest sees 2 players, the guest leaves cleanly, no EXCEPTION in either log.
# Both versions have the debug pipe (the 21.0 release does; the 21.1 build used here is the -Dev build), so both are driven the same way. The 21.0 release is NOT part of this repository: give its zip in -OldZip
# (default: zar-multiplayer-v21.zip next to the tools folder). It is only READ; it is extracted into the throwaway copy <repo>\gc18. The 21.1 side runs from the throwaway copy <repo>\gc. Both copies are deleted afterwards.
param([string]$OldZip = '', [switch]$KeepCopy)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $gc18 = Join-Path $root 'gc18'; $build = $DevBuildDir
if ($OldZip -eq '') { $OldZip = Join-Path (Split-Path $ToolsDir -Parent) 'zar-multiplayer-v21.zip' }
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes are running: not starting anything (never touching them)' }
if (-not (Test-Path $OldZip)) { throw "the 21.0 release zip is not at $OldZip (use -OldZip)" }
if (-not (Test-Path (Join-Path $build 'zar-multiplayer.dll'))) { throw 'build the DEVELOPMENT DLLs first: src\build.ps1 -Dev (<repo>\out\build-dev)' }
foreach ($d in $gc, $gc18) { if (Test-Path $d) { throw "$d exists already" } }
foreach ($p in 28015) { if (@(Get-NetTCPConnection -State Listen -LocalPort $p -ErrorAction SilentlyContinue).Count) { throw "port $p is already in use on this PC: the test needs it" } }
foreach ($d in $gc, $gc18) { robocopy $GameCopy $d /E /NFL /NDL /NJH /NJS /NP | Out-Null; if (-not (Test-Path (Join-Path $d 'zombies-arent-real.exe'))) { throw "throwaway copy $d failed" } }
# 21.1 (dev build) into gc
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod = Join-Path $gc 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll') -Force; Set-Content (Join-Path $mod 'zar.ini') "role = off`r`n" -Encoding ascii
# 21.0 (the release zip, read only) into gc18
Add-Type -AssemblyName System.IO.Compression.FileSystem
$tmpx = Join-Path $gc18 '_zip'; [IO.Compression.ZipFile]::ExtractToDirectory($OldZip, $tmpx)
Copy-Item (Join-Path $tmpx 'dbghelp.dll') (Join-Path $gc18 'dbghelp.dll') -Force
$mod18 = Join-Path $gc18 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod18; Copy-Item (Join-Path $tmpx 'mods\zar-multiplayer\zar-multiplayer.dll') (Join-Path $mod18 'zar-multiplayer.dll') -Force; Set-Content (Join-Path $mod18 'zar.ini') "role = off`r`n" -Encoding ascii
Remove-Item $tmpx -Recurse -Force
. "$PSScriptRoot\live-lib24.ps1"
$old = Get-FileHash (Join-Path $mod18 'zar-multiplayer.dll'); $new = Get-FileHash (Join-Path $mod 'zar-multiplayer.dll')
$pass = 0; $fail = 0; function Ok([bool]$c, [string]$m) { if ($c) { $script:pass++; Say "  PASS  $m" } else { $script:fail++; Say "  FAIL  $m" } }
$KEY = 'InteropKey21'; $NOLEGACY = @{ ZAR_DATA_PORT = ''; ZAR_CTL_PORT = '' }     # (the lib adds the v18 three-port variables for the second copy: the 21.0 mod ignores them anyway, they are cleared here)
function Mod-Version([int]$id) { $l = @(Mod-Log $id | ? { $_ -match 'zarhook zar-multiplayer (\S+)' } | Select-Object -First 1); if ($l.Count) { [void]($l[0] -match 'zarhook zar-multiplayer (\S+)'); return $Matches[1] } return '?' }
function Run-Pair([string]$name, [bool]$oldHost) {
    Say "--- $name ---"
    $H = Boot $(if ($oldHost) { $NOLEGACY } else { @{} }) 6 -V18:$oldHost
    $G = Boot $(if ($oldHost) { @{} } else { $NOLEGACY }) 6 -V18:(-not $oldHost)
    Ok ((Mod-Version $H) -eq $(if ($oldHost) { '21.0' } else { '21.1' }) -and (Mod-Version $G) -eq $(if ($oldHost) { '21.1' } else { '21.0' })) "host runs mod $(Mod-Version $H), guest runs mod $(Mod-Version $G)"
    $null = Tc $H "host 28015 key=$KEY"; $sh = Wait-State $H 'hosting-waiting' 20; Ok ($sh['state'] -eq 'hosting-waiting') "host up: $($sh['state'])"
    $sg = $null; $null = Tc $G "join 127.0.0.1:28015 wrong-key"; $sw = Wait-State $G 'failed' 20; Ok ($sw['state'] -eq 'failed') "a wrong password is refused: guest state $($sw['state']) (fail=$($sw['fail']))"
    $null = Tc $G 'leave'; $null = Wait-State $G 'idle' 15; Start-Sleep -Seconds 2
    $null = Tc $G "join 127.0.0.1:28015 $KEY"; $sg = Wait-State $G 'joined' 30; Ok ($sg['state'] -eq 'joined') "guest joined with the right password: $($sg['state'])"
    $sh = Wait-State $H 'hosting' 20 2; Ok ($sh['state'] -eq 'hosting' -and $sh['players'] -eq '2') "host sees the roster: state $($sh['state']), players $($sh['players'])"
    $sg = Wait-State $G 'joined' 10 2; Ok ($sg['players'] -eq '2') "guest sees the roster: players $($sg['players'])"
    Start-Sleep -Seconds 5; Ok ((St $G)['state'] -eq 'joined' -and (St $H)['players'] -eq '2') 'still 2 players after 5 s (no drop, no desync of the control link)'
    $null = Tc $G 'leave'; $sg2 = Wait-State $G 'idle' 20; Ok ($sg2['state'] -eq 'idle') "guest left cleanly: $($sg2['state'])"
    # the game's co-op is lockstep with one partner: when the only guest leaves, the host's session ends (state failed / idle, or back to waiting) - the same in 21.0 and 21.1 (see smoke-test24.ps1)
    $t0 = Get-Date; do { $sh2 = St $H; if ($sh2['state'] -in 'idle', 'failed', 'hosting-waiting') { break }; Start-Sleep -Milliseconds 300 } while (((Get-Date) - $t0).TotalSeconds -lt 25)      # 'leaving' is the transient teardown state
    $hl2 = (Mod-Log $H) -join "`n"
    Ok (($sh2['state'] -in 'idle', 'failed', 'hosting-waiting') -and [int]$sh2['players'] -le 1 -and $hl2 -match 'API: session ended|API: tearing the session down|SESSION: control link of guest 1 closed') "host noticed the leave: state $($sh2['state']), players $($sh2['players']), its log shows the guest's control link closing / the session ending"
    foreach ($id in $H, $G) { Ok (((Mod-Log $id) -join "`n") -notmatch 'EXCEPTION') "instance ${id}: no EXCEPTION line" }
    $hl = (Mod-Log $H) -join "`n"; Ok ($hl -match 'SESSION: control link 0 bound to guest 1') 'host log: the control link was bound to guest 1 (handshake of both versions)'
    $null = Tc $H 'leave'; Start-Sleep -Seconds 2
    Stop-Mine $G; Stop-Mine $H; Start-Sleep -Seconds 2
}
try {
    Say "=== live-test-interop $(Get-Date -Format s): 21.0 DLL $($old.Hash.Substring(0, 16))... (release zip, read only) <-> 21.1 DLL $($new.Hash.Substring(0, 16))... (dev build) ==="
    Run-Pair 'A: host 21.0 + guest 21.1' $true
    Run-Pair 'B: host 21.1 + guest 21.0' $false
}
finally {
    Stop-All; Start-Sleep -Seconds 2
    Say "=== RESULT: $pass passed, $fail failed ==="
    $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" -or $_.Path -like "$gc18*" }); Say "game processes still running from the throwaway copies: $($left.Count)"
    if (-not $KeepCopy) { if ($left.Count -eq 0) { Remove-Item $gc, $gc18 -Recurse -Force; Say 'throwaway copies deleted' } else { Say "NOT deleting the copies: processes still running" } }
}
exit $(if ($fail) { 1 } else { 0 })
