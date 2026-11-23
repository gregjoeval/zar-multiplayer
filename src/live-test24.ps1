# live-test24.ps1 (stage 24, mod 21.1, development only): the Steam logging inside the normal mode and the Steam mode on REAL Steam, run from the throwaway copy <repo>\gc (made from the game copy, deleted afterwards; never the Steam install).
# One instance at a time, started with env overrides for that process only (zar.ini of the copy stays role = off). Runs against the DEVELOPMENT build (src\build.ps1 -Dev). Sections: A role menu, steamlog default; B role menu, steamlog = 0; C role steam-observe (unchanged); D role off (nothing at all); E menu with an ini-only setting is covered by the unit tests.
# Each instance is stopped by this script (only the PIDs it started). Needs the Steam client RUNNING (never started or controlled by this script). It creates one lobby on the account for a moment (section F) and sends NO invite.
# Section H (a made-up +connect_lobby id: the mod's look-in JoinLobby on it) only runs with -WithForeignLobbyJoin; without it no lobby of anybody else is ever joined.
param([switch]$KeepCopy, [switch]$WithForeignLobbyJoin, [string]$BuildDir = '')      # -BuildDir <folder with dbghelp.dll + zar-multiplayer.dll>: test another build (e.g. the 21.0 pair) instead of the development build
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $build = if ($BuildDir) { (Resolve-Path $BuildDir).Path } else { $DevBuildDir }
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes of the user are running: not starting anything' }
if (-not (Get-Process steam -ErrorAction SilentlyContinue)) { throw 'the Steam client is not running: this test needs it (and never starts it)' }
if (-not (Test-Path (Join-Path $build 'zar-multiplayer.dll'))) { throw 'build the DEVELOPMENT DLLs first: src\build.ps1 -Dev (<repo>\out\build-dev)' }
if (Test-Path $gc) { throw "$gc exists already" }
robocopy $GameCopy $gc /E /NFL /NDL /NJH /NJS /NP | Out-Null
if (-not (Test-Path (Join-Path $gc 'zombies-arent-real.exe'))) { throw 'throwaway copy failed' }
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod0 = Join-Path $gc 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod0; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod0 'zar-multiplayer.dll') -Force
Set-Content (Join-Path $mod0 'zar.ini') "role = off`r`n" -Encoding ascii
. "$PSScriptRoot\live-lib24.ps1"
$exe = Join-Path $gc 'zombies-arent-real.exe'; $gameLogs = Join-Path $gc 'logs'
$pass = 0; $fail = 0; function Ok([bool]$c, [string]$m) { if ($c) { $script:pass++; Say "  PASS  $m" } else { $script:fail++; Say "  FAIL  $m" } }
function Txt([string]$f) { if (Test-Path $f) { return ((Get-Content $f) -join "`n") } return '' }
Say "=== live-test24 $(Get-Date -Format s) (throwaway copy, mod 21.1 dev build) ==="
try {
    Say '--- A: role = menu, steamlog not set (default) ---'
    $id = Boot @{} 6; $o = Join-Path $live "zar-steam-observe-$id.log"; $m = Join-Path $live "zar-multiplayer-$id.log"
    Ok ((Test-Path $o) -and (Test-Path $m)) "A both log files exist (zar-multiplayer-$id.log, zar-steam-observe-$id.log)"
    $ot = Txt $o; $mt = Txt $m
    Ok ($ot -match 'INSTALL OK: all 19 slots verified \(RVA, real export, exactly the jmp thunk\) and patched') 'A observer: INSTALL OK, all 19 slots verified and patched'
    Ok (([regex]::Matches($ot, 'INSTALL slot rva=0x[0-9a-f]+ SteamAPI_')).Count -eq 19) 'A observer: 19 INSTALL slot lines'
    Ok ($ot -match 'role=menu \(steamlog = 1\)') 'A observer header says role=menu (steamlog = 1)'
    $ev = ([regex]::Matches($ot, "`n")).Count; Ok ($ev -gt 25) "A observer log has Steam events beyond the install lines ($ev lines)"
    Ok ($mt -match 'STEAMLOG: Steam import wrappers installed \(steamlog = 1, steam = 1\): all 19 Steam import slots verified and patched; logging into zar-steam-observe-') 'A mod log: STEAMLOG line says installed, 19 slots'
    Ok ($mt -match 'MENU idle:.*INSTALLED: exactly one code hook.*PLUS, in the exe''s import table only.*19 Steam import wrappers') 'A MENU idle summary mentions the Steam wrappers'
    Ok ($mt -match 'OVL first frame drawn') 'A the panel drew its first frame'
    Ok ($mt -notmatch 'EXCEPTION|WARN|REFUSED|DISABLED|INACTIVE' -and $ot -notmatch 'EXCEPTION|REFUSED') 'A no EXCEPTION / WARN / REFUSED / DISABLED / INACTIVE in either log'
    $s = St $id; Ok ($s['state'] -eq 'idle') "A API state idle ($($s['state']))"
    Ok ($ot -notmatch '76561\d{12}') 'A no raw SteamID64 in the observer log'
    Say ('      observer log head: ' + ((Get-Content $o | Select-Object -First 6) -join ' || ').Substring(0, 400))
    $pp = Get-Process -Id $id; $null = $pp.CloseMainWindow(); for ($k = 0; $k -lt 20 -and -not $pp.HasExited; $k++) { Start-Sleep -Milliseconds 500 }; Say "      graceful close: exited=$($pp.HasExited)"; Stop-Mine $id; Start-Sleep 2
    $fin = Txt $o; Ok ($fin -match 'STATS|stats|SUMMARY|summary') "A final statistics line written at exit"
    Say '--- B: role = menu, ZAR_STEAMLOG=0 ---'
    $id = Boot @{ ZAR_STEAMLOG = '0' } 6; $o = Join-Path $live "zar-steam-observe-$id.log"; $m = Join-Path $live "zar-multiplayer-$id.log"; $mt = Txt $m
    Ok ((Test-Path $m) -and -not (Test-Path $o)) 'B zar-multiplayer log exists, NO observer log'
    Ok ($mt -match 'STEAMLOG: Steam import wrappers installed \(steamlog = 0, steam = 1\)') 'B STEAMLOG: wrappers installed without a log (the Steam mode wants them)'
    Ok ($mt -match 'MENU idle:.*steamlog = 0, steam = 1' -and $mt -match 'OVL first frame drawn' -and $mt -notmatch 'EXCEPTION|WARN|REFUSED|DISABLED') 'B MENU idle line says no wrappers; panel drew; no errors'
    $s = St $id; Ok ($s['state'] -eq 'idle') "B API state idle ($($s['state']))"
    Stop-Mine $id; Start-Sleep 2
    Say '--- C: role = steam-observe (unchanged) ---'
    $id = Start-Zar @{ ZAR_ROLE = 'steam-observe'; ZAR_TEST_CONTROL = '' }; Ok (Wait-Window $id 90) 'C window appeared'; Start-Sleep 10
    $o = Join-Path $live "zar-steam-observe-$id.log"; $m = Join-Path $live "zar-multiplayer-$id.log"; $ot = Txt $o
    Ok ((Test-Path $o) -and -not (Test-Path $m)) 'C observer log exists, no zar-multiplayer log'
    Ok ($ot -match 'role=steam-observe' -and $ot -match 'INSTALL OK: all 19 slots verified' -and $ot -match 'No Winsock hook, no command line argument' -and $ot -notmatch 'EXCEPTION|REFUSED') 'C observer header / INSTALL OK as before'
    Ok ((Title $id) -match '\[OBSERVE\]') "C title tag [OBSERVE] ($(Title $id))"
    Stop-Mine $id; Start-Sleep 2
    Say '--- D: role = off (nothing at all) ---'
    $id = Start-Zar @{ ZAR_ROLE = 'off'; ZAR_TEST_CONTROL = '' }; Ok (Wait-Window $id 90) 'D window appeared'; Start-Sleep 6
    Ok (-not (Test-Path (Join-Path $live "zar-steam-observe-$id.log")) -and -not (Test-Path (Join-Path $live "zar-multiplayer-$id.log"))) 'D role off: no log file of either kind'
    Stop-Mine $id; Start-Sleep 2
    $modDir = Join-Path $gc 'mods\zar-multiplayer'; $flag = Join-Path $modDir 'DISABLED'; $offDir = Join-Path $gc 'mods\zar-multiplayer-away'
    Say '--- E: the loader and the new folder name ---'
    $id = Start-Zar @{ ZAR_ROLE = 'menu'; ZAR_TEST_CONTROL = '' }; Ok (Wait-Window $id 90) 'E1 (folder present) window appeared'; Start-Sleep 5
    Ok ((Test-Path (Join-Path $live "zar-multiplayer-$id.log")) -and (Test-Path (Join-Path $live "zar-steam-observe-$id.log"))) 'E1 loader loaded mods\zar-multiplayer\zar-multiplayer.dll (its logs exist)'
    Stop-Mine $id; Start-Sleep 2
    try {
        New-Item -ItemType File $flag | Out-Null
        $id = Start-Zar @{ ZAR_ROLE = 'menu'; ZAR_TEST_CONTROL = '' }; Ok (Wait-Window $id 90) 'E2 (DISABLED present) window appeared'; Start-Sleep 5
        Ok (-not (Test-Path (Join-Path $live "zar-multiplayer-$id.log")) -and -not (Test-Path (Join-Path $live "zar-steam-observe-$id.log")) -and -not ((Title $id) -match 'multiplayer|OBSERVE|HOST')) "E2 DISABLED: mod not loaded: no log file, plain window title ($(Title $id))"
        Stop-Mine $id; Start-Sleep 2
    } finally { Remove-Item $flag -Force -ErrorAction SilentlyContinue }
    try {
        Rename-Item $modDir $offDir
        $id = Start-Zar @{ ZAR_ROLE = 'menu'; ZAR_TEST_CONTROL = '' }; Ok (Wait-Window $id 90) 'E3 (folder absent) the game starts normally'; Start-Sleep 5
        Ok (-not (Test-Path (Join-Path $live "zar-multiplayer-$id.log"))) 'E3 folder absent: mod not loaded, no log file, game window up'
        Stop-Mine $id; Start-Sleep 2
    } finally { if (-not (Test-Path $modDir) -and (Test-Path $offDir)) { Rename-Item $offDir $modDir } }
    Say '--- F: Steam mode on real Steam (this PC''s own account; no invite is sent, nobody''s lobby is joined) ---'
    $id = Boot @{ ZAR_STEAM_NO_OVERLAY = '1' } 8; $mt0 = Txt (Join-Path $live "zar-multiplayer-$id.log")
    Ok ($mt0 -match 'STEAMNET: Steam mode READY: all Steam functions resolved from steam_api64.dll and verified') 'F1 Steam mode READY (all functions resolved and verified)'
    Say ('      ' + (($mt0 -split "`n" | ? { $_ -match 'STEAMNET: Steam mode READY|STEAMNET: interface' }) -join ' || ').Substring(0, 420))
    $ss = Tc $id 'steamstate'; Ok ($ss -match 'steam avail=1') "F1 steamstate: avail=1 ($(($ss -split "`n")[0]))"
    $rc = Tc $id 'hoststeam'; Ok ($rc -match 'rc=none') "F2 hoststeam accepted ($(($rc -split "`n")[0]))"
    $s = Wait-State $id 'hosting-waiting' 40; Ok ($s['state'] -eq 'hosting-waiting') "F2 hosting with Steam: $($s['state']) (players $($s['players']))"
    Start-Sleep 2; $mt1 = Txt (Join-Path $live "zar-multiplayer-$id.log"); $ml = $mt1 -split "`n"
    Ok ($mt1 -match 'STEAMNET creating a lobby \(type 1, max 8 members\)') 'F2 lobby creation requested (friends-only, 8 members)'
    Ok ($mt1 -match 'STEAMNET lobby created: lobby#1 \(max 8\), data zmpl=21 set \(read back\)') 'F2 lobby created by Steam; lobby data zmpl=21 set and read back'
    Ok ($mt1 -match 'STEAMNET invite dialog skipped \(test flag') 'F2 invite dialog call skipped by the test flag (the overlay needs interaction)'
    Ok ($mt1 -match 'API: host with STEAM requested: no public port at all' -and $mt1 -match 'API: Steam lobby is open') 'F2 API says: no public port; lobby open'
    $lis = @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }); Say "      LISTEN: $($lis -join '  ')"
    Ok ($lis.Count -ge 1 -and @($lis | ? { $_ -notmatch '^127\.' }).Count -eq 0) 'F2 every listener is on 127.0.0.1 (no public listener)'
    $ss = Tc $id 'steamstate'; Say "      $(($ss -split "`n")[0..1] -join ' | ')"
    Ok ($ss -match 'mode=1' -and $ss -match 'core_st=3' -and $ss -match 'members=1') 'F2 steamstate: mode 1 (host), lobby open, 1 member'
    Ok ($ss -match 'consumed callbacks ([2-9]|[1-9][0-9]+)') 'F2 the mod took its own lobby callbacks out of the game''s queue (consumed >= 2)'
    $gl = Game-Log $id; Say "      the game's own co-op log: $($gl.Count) lines"; Ok (@($gl | ? { $_ -match 'Steam event|lobby|Lobby|INVITE' }).Count -eq 0) 'F2 the game''s own co-op log shows NO Steam lobby event (the game never saw the mod''s lobby)'
    $ot = Txt (Join-Path $live "zar-steam-observe-$id.log"); Ok ($ot -match 'CB id=504' -or $ot -match 'CB id=703') 'F2 the observer saw Steam deliver the lobby callbacks (so the absence in the game''s log is the mod''s consuming)'
    Ok ($mt1 -notmatch 'EXCEPTION|WARN|DISABLED') 'F2 no EXCEPTION / WARN / DISABLED in the mod log'
    $rc = Tc $id 'hoststeam'; Ok ($rc -match 'rc=wrong-state') 'F3 a second hoststeam while hosting is refused (wrong-state)'
    $rc = Tc $id 'steaminvite'; Ok ($rc -match 'rc=none') 'F3 steaminvite accepted (the dialog call itself is skipped by the test flag)'
    Start-Sleep 1; $rc = Tc $id 'leave'; $s = Wait-State $id 'idle' 20; Ok ($s['state'] -eq 'idle') "F4 leave: state idle ($($s['state']))"
    Start-Sleep 1; $mt2 = Txt (Join-Path $live "zar-multiplayer-$id.log"); Ok ($mt2 -match 'STEAMNET lobby left: lobby#1') 'F4 the lobby was left'
    $lis2 = @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue); $conn2 = @(Get-NetTCPConnection -OwningProcess $id -ErrorAction SilentlyContinue | ? { $_.State -ne 'Listen' -and $_.RemoteAddress -match '^127\.' })
    Say "      after leave: listeners $($lis2.Count), loopback connections $($conn2.Count)"; Ok ($lis2.Count -eq 0 -and $conn2.Count -eq 0) 'F4 every socket of the session is gone (no listener, no loopback connection)'
    $ss = Tc $id 'steamstate'; Ok ($ss -match 'mode=0' -and $ss -match 'core_mode=0') 'F4 steamstate: idle again'
    $rc = Tc $id 'hoststeam'; $s = Wait-State $id 'hosting-waiting' 40; Ok ($s['state'] -eq 'hosting-waiting') "F5 a SECOND Steam host start works ($($s['state']))"
    Start-Sleep 2; $mt3 = Txt (Join-Path $live "zar-multiplayer-$id.log"); Ok (([regex]::Matches($mt3, 'STEAMNET lobby created:')).Count -eq 2) 'F5 two lobbies were created in this run (one per start)'
    $rc = Tc $id 'leave'; $s = Wait-State $id 'idle' 20; Ok ($s['state'] -eq 'idle') 'F5 second session left cleanly'
    $gl = Game-Log $id; Ok (@($gl | ? { $_ -match 'Steam event|lobby|Lobby|INVITE' }).Count -eq 0) 'F5 the game''s co-op log still shows no Steam lobby event after both sessions'
    $ot = Txt (Join-Path $live "zar-steam-observe-$id.log"); Say '      observer log lines about lobbies: '; foreach ($l in @($ot -split "`n" | ? { $_ -match 'LOBBY|CB id=50[0-9]|CB id=703' } | Select-Object -First 8)) { Say "        $($l.Substring(0, [Math]::Min(150, $l.Length)))" }
    Ok ($ot -notmatch 'EXCEPTION') 'F5 observer log: no exception'
    Stop-Mine $id; Start-Sleep 2
    Say '--- G: switches: steam = 0 and steamlog = 0 ---'
    $id = Boot @{ ZAR_STEAM = '0'; ZAR_STEAMLOG = '0' } 6; $mt = Txt (Join-Path $live "zar-multiplayer-$id.log")
    Ok ($mt -match 'STEAMLOG: off \(steamlog = 0, steam = 0\)' -and $mt -match 'MENU idle:.*no Steam wrappers' -and -not (Test-Path (Join-Path $live "zar-steam-observe-$id.log"))) 'G1 steam = 0 + steamlog = 0: no wrapper, no observer log'
    $rc = Tc $id 'hoststeam'; Ok ($rc -match 'rc=steam-unavailable') "G1 hoststeam is refused: $(($rc -split "`n")[0])"; $s = St $id; Ok ($s['state'] -eq 'idle' -and $s['_text'] -match 'switched off') "G1 state idle, the reason says the Steam mode is switched off"
    Stop-Mine $id; Start-Sleep 2
    $id = Boot @{ ZAR_STEAM = '0' } 6; $mt = Txt (Join-Path $live "zar-multiplayer-$id.log"); Ok ($mt -match 'STEAMLOG: Steam import wrappers installed \(steamlog = 1\)' -and (Test-Path (Join-Path $live "zar-steam-observe-$id.log"))) 'G2 steam = 0 with steamlog on: the observer works as in version 20'
    $rc = Tc $id 'hoststeam'; Ok ($rc -match 'rc=steam-unavailable') 'G2 hoststeam refused (switched off)'
    Stop-Mine $id; Start-Sleep 2
    $id = Boot @{ ZAR_STEAMLOG = '0' } 8; $mt = Txt (Join-Path $live "zar-multiplayer-$id.log"); Ok ($mt -match 'STEAMLOG: Steam import wrappers installed \(steamlog = 0, steam = 1\)' -and -not (Test-Path (Join-Path $live "zar-steam-observe-$id.log")) -and $mt -match 'STEAMNET: Steam mode READY') 'G3 steamlog = 0 with the Steam mode on: wrappers installed, no observer log, Steam mode READY'
    Stop-Mine $id; Start-Sleep 2
    if ($WithForeignLobbyJoin) {
Say '--- H: +connect_lobby (launch argument) is taken by the mod, found not to be a mod lobby and handed back to the game ---'
    $id = Boot @{ ZAR_STEAM_NO_OVERLAY = '1' } 8 -GameArgs '+connect_lobby 109775240917155841'
    Start-Sleep 6; $mt = Txt (Join-Path $live "zar-multiplayer-$id.log"); $ot = Txt (Join-Path $live "zar-steam-observe-$id.log")
    Ok ($mt -match 'STEAMNET launch argument \+connect_lobby: lobby#1 held') 'H1 the mod took the launch-argument lobby before the game did'
    Ok ($mt -match 'STEAMNET invite for lobby#1: no usable lobby data' -and $mt -match 'joining the lobby to look at it' -and $mt -match 'the launch argument goes back to the game unchanged' -and $mt -match 'STEAMNET: the launch-argument lobby is not a mod lobby: handed back to the game unchanged') 'H1 no usable lobby data (real Steam: answered failed, or refused / timed out the look-in join): the launch argument is restored for the game'
    Ok ($ot -match 'LOBBY JoinLobby lobby=lobby#') 'H1 the game then made its own JoinLobby call (the hand-back works; the lobby id does not exist, nobody is joined)'
    Stop-Mine $id; Start-Sleep 2
} else { Say '--- H: skipped (no foreign / made-up lobby is joined unless -WithForeignLobbyJoin is given) ---' }
    Ok ((Test-Path $modDir) -and -not (Test-Path $flag)) 'E4 throwaway copy restored (folder back, no DISABLED file)'} finally { Stop-All; Start-Sleep -Seconds 2; $left0 = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); if (-not $KeepCopy -and $left0.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } }
$left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue)
Say "game processes still running: $($left.Count)"
Say "live-test24: $pass passed, $fail failed"; exit $(if ($fail) { 1 } else { 0 })