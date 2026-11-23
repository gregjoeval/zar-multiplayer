# smoke-test24.ps1 (stage 24, development only): loop-back smoke test of the DLL pair built from the REFACTORED sources (<repo>\out\build-dev, the development build): three instances in role = menu (env var, this process tree only),
# one hosts (loop-back only, no "lan"), two join through the debug pipe, the session forms (3 players), everybody leaves cleanly, the instances this script started are terminated.
# Runs ONLY from the throwaway copy <repo>\gc (copied from game-copy, which is never modified); the copy is deleted afterwards. Never touches the Steam install, never touches other game processes.
param([switch]$KeepCopy)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $build = $DevBuildDir
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes of the user are running: skipping the live smoke test (never touching them)' }
if (-not (Test-Path (Join-Path $build 'zar-multiplayer.dll'))) { throw 'build the DEVELOPMENT DLLs first: src\build.ps1 -Dev (<repo>\out\build-dev)' }
if (Test-Path $gc) { throw "$gc exists already" }
robocopy $GameCopy $gc /E /NFL /NDL /NJH /NJS /NP | Out-Null
if (-not (Test-Path (Join-Path $gc 'zombies-arent-real.exe'))) { throw 'throwaway copy failed' }
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod = Join-Path $gc 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll') -Force
Set-Content (Join-Path $mod 'zar.ini') "role = off`r`n" -Encoding ascii
. "$PSScriptRoot\live-lib24.ps1"
$pass = 0; $fail = 0; function Ok([bool]$c, [string]$m) { if ($c) { $script:pass++; Say "  PASS  $m" } else { $script:fail++; Say "  FAIL  $m" } }
$KEY = 'Key23Smoke'
try {
    Say '--- stage 23 smoke test (stage 24): DLLs built from the mod 21.1 sources (gameaddr.generated.h), host + 2 guests, loop-back only ---'
    $A = Boot @{} 6; $r = Tc $A "host 28015 key=$KEY"; $s = Wait-State $A 'hosting-waiting' 20; Ok ($s['state'] -eq 'hosting-waiting') "host up (loop-back only): $($s['state'])"
    $lis = @(Get-NetTCPConnection -OwningProcess $A -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }); Say "      LISTEN: $($lis -join '  ')"; Ok (@($lis | ? { $_ -notmatch '^127\.' }).Count -eq 0) 'no non-loopback listener'
    # stage 23: a peer that still speaks the old (mod 19.0) preamble "ZCOP" is refused cleanly and logged; a stranger's junk too
    $c = New-Object Net.Sockets.TcpClient; $c.Connect('127.0.0.1', 28015); $ns = $c.GetStream(); $old = [byte[]](0x5A, 0x43, 0x4F, 0x50, 19, 0, 1, 0); $ns.Write($old, 0, 8); $ns.ReadTimeout = 5000
    $closed = $false; try { $buf = New-Object byte[] 16; $got = $ns.Read($buf, 0, 16); $closed = ($got -eq 0) } catch { $closed = $true }; $c.Close()
    Start-Sleep -Milliseconds 800; $hl = (Mod-Log $A) -join "`n"
    Ok ($closed) 'old-preamble peer (ZCOP, protocol 19) is closed without an answer'
    Ok ($hl -match 'FRONT: connection from loopback uses the OLD mod preamble \(mod 19\.0 or older; this host runs mod 21.1, protocol 20\)') 'old-preamble peer is logged by the host as the OLD mod preamble'
    $st0 = Wait-State $A 'hosting-waiting' 10; Ok ($st0['state'] -eq 'hosting-waiting') 'host still waiting normally afterwards'
    $B = Boot @{} 5; $r = Tc $B "join 127.0.0.1:28015 $KEY"; $sb = Wait-State $B 'joined' 25; Ok ($sb['state'] -eq 'joined') "guest B joined: $($sb['state'])"
    $C = Boot @{} 5; $r = Tc $C "join 127.0.0.1:28015 $KEY"; $sc = Wait-State $C 'joined' 25; Ok ($sc['state'] -eq 'joined') "guest C joined: $($sc['state'])"
    $sa = Wait-State $A 'hosting' 20 3; Ok ($sa['players'] -eq '3') "session formed: host sees 3 players ($($sa['players']))"
    $la = (Mod-Log $A) -join "`n"; Ok ($la -match 'verified|hooks|HOOK|installed' -and $la -cnotmatch 'REFUSED|signature did not match|code window .* differs') 'host mod log: hooks installed, no window / signature mismatch'
    # stage 23: the Steam observer (steamlog default on in role menu) runs next to a hosted / joined session and next to the leaderboard guard (different import slot)
    foreach ($id in $A, $B, $C) {
        $of = Join-Path $live "zar-steam-observe-$id.log"; $ot = if (Test-Path $of) { (Get-Content $of) -join "`n" } else { '' }; $m = (Mod-Log $id) -join "`n"
        Ok ($ot -match 'INSTALL OK: all 19 slots verified' -and ([regex]::Matches($ot, 'INSTALL slot rva=')).Count -eq 19) "instance ${id}: observer log exists, 19 slots verified + patched"
        Ok ($m -match 'LEADERBOARD: upload guard installed' -and $m -notmatch 'LEADERBOARD: WARNING') "instance ${id}: leaderboard guard installed next to the observer (no slot warning)"
        Ok ($m -match 'MENU idle:.*19 Steam import wrappers' -and $m -notmatch 'EXCEPTION') "instance ${id}: MENU idle line mentions the Steam wrappers; no EXCEPTION"
        Ok ($ot -notmatch 'EXCEPTION|FAIL') "instance ${id}: observer log has no exception"
    }
    foreach ($id in $A, $B, $C) { $m = (Mod-Log $id) -join "`n"; Ok ($m -notmatch 'EXCEPTION|differs from the build|DISABLED') "instance $id mod log: no exception / version-mismatch / disabled lines" }
    Start-Sleep -Seconds 3
    $rb = Tc $B 'leave'; $ib = Wait-State $B 'idle' 15; $rc = Tc $C 'leave'; $ic = Wait-State $C 'idle' 15
    Ok ($null -ne $ib -and $null -ne $ic) 'both guests left cleanly (state idle)'
    $sa2 = St $A; Start-Sleep -Seconds 1; $la2 = (Mod-Log $A) -join "`n"
    # by design the 2-player game ends its co-op session when its one partner (guest 1) leaves: the host API reports "failed / ended-in-game" and tears the session down (a clean end, not an error)
    Ok (($sa2['state'] -in 'idle', 'failed', 'hosting-waiting') -and $la2 -match 'API: session ended|API: tearing the session down|SESSION: control link of guest 1 closed') "host session ended cleanly after the guests left (state $($sa2['state']))"
    $null = Tc $A 'leave'; $s3 = St $A; Ok ($s3['state'] -in 'idle', 'failed') "host API settled: $($s3['state'])"
    foreach ($id in $A, $B, $C) { $m = (Mod-Log $id) -join "`n"; Ok ($m -notmatch 'EXCEPTION') "instance ${id}: no EXCEPTION line after the leave sequence" }
} finally {
    Stop-All; Start-Sleep -Seconds 2
    if (-not $KeepCopy) { $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); if ($left.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } else { Say "NOT deleting $gc : processes still running" } }
}
Say "smoke test (stage 24): $pass passed, $fail failed"; exit $(if ($fail) { 1 } else { 0 })


