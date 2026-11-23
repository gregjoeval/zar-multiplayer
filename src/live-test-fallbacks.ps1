# live-test-fallbacks.ps1 (mod 21.1, development only): loop-back live tests of the mod's FALLBACK and MESSAGE behaviour with REAL game windows. Sections:
#   v  game version differs (ZAR_FORCE_VERSION_FAIL=1): mod inactive, title, exactly ONE message box that does not block the game, version-notice.txt marker, no second box, no hook / socket (start-time host,
#      start-time guest, role = menu)
#   f  panel fall-backs: ZAR_OVERLAY=0 (no overlay hook) and ZAR_FORCE_OVERLAY_FAIL=verify|shader (overlay state failed, title / log say so); hosting and joining through the debug pipe still work
#   m  in-game notices against the real game: 2 players (no mod notice, the game's own status text unchanged), then host + 2 guests (join notices in order, the game's own "told the player" log agrees,
#      roster summary line, status-line substitution, latency table) and one guest leaving (leave notice, roster update)
#   o  messages = 0 (ZAR_MESSAGES=0): no notices, no summary, no status-line change in a host + 2 guests session
#   k  wrong password at start time: the guest's notice "MULTIPLAYER: host refused - wrong password" (the host shows nothing)
# (the "host absent" notice text is checked by live-test-direct.ps1 section j)
# Usage: powershell -File src\live-test-fallbacks.ps1 [-Section v,f] [-KeepCopy]
# Everything is loop-back only (nothing binds 0.0.0.0, so Windows Firewall never asks). Instances run from the THROWAWAY copy <repo>\gc (robocopy of the game copy + the DLLs of <repo>\out\build-dev (the development build); deleted
# afterwards; the version-notice.txt marker lives inside that copy only). Only PIDs this script started are stopped / have a message box closed. Logs: <repo>\logs\live\ (+ live-test-fallbacks.txt).
param([string[]]$Section = @('v', 'f', 'm', 'o', 'k'), [switch]$KeepCopy)
$Section = @($Section | % { $_ -split ',' })
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $build = $DevBuildDir
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes are running: not starting anything (never touching them)' }
foreach ($p in 28015, 29015) { if (@(Get-NetTCPConnection -State Listen -LocalPort $p -ErrorAction SilentlyContinue).Count) { throw "port $p is already in use on this PC: the test needs it" } }
if (-not (Test-Path (Join-Path $build 'zar-multiplayer.dll'))) { throw 'build the DEVELOPMENT DLLs first: src\build.ps1 -Dev (<repo>\out\build-dev)' }
if (Test-Path $gc) { throw "$gc exists already" }
robocopy $GameCopy $gc /E /NFL /NDL /NJH /NJS /NP | Out-Null
if (-not (Test-Path (Join-Path $gc 'zombies-arent-real.exe'))) { throw 'throwaway copy failed' }
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod = Join-Path $gc 'mods\zar-multiplayer'; $null = New-Item -ItemType Directory -Force $mod; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll') -Force
Set-Content (Join-Path $mod 'zar.ini') "role = off`r`n" -Encoding ascii
$marker = Join-Path $mod 'version-notice.txt'; Remove-Item $marker -ErrorAction SilentlyContinue
. "$PSScriptRoot\live-lib24.ps1"
$ownLog = Join-Path $live 'live-test-fallbacks.txt'; Set-Content $ownLog '' -Encoding ascii
function Say([string]$m) { Write-Host $m; Add-Content -Path (Join-Path $live 'live-results.txt') -Value $m; Add-Content -Path $ownLog -Value $m }
$res = @{ pass = 0; fail = 0; skip = 0 }
function Ok([bool]$c, [string]$m) { if ($c) { $res.pass++; Say "  PASS  $m" } else { $res.fail++; Say "  FAIL  $m" } }
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Runtime.InteropServices; using System.Text;
public static class ZWB {
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  // all top-level windows of one process: "handle|class|visible|title"
  public static List<string> Windows(uint pid) {
    var r = new List<string>();
    EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p == pid) { var c = new StringBuilder(256); var t = new StringBuilder(512); GetClassNameW(h, c, 256); GetWindowTextW(h, t, 512); r.Add(h.ToInt64() + "|" + c + "|" + (IsWindowVisible(h) ? "visible" : "hidden") + "|" + t); } return true; }, IntPtr.Zero);
    return r;
  }
  public static void Close(long h) { PostMessageW(new IntPtr(h), 0x10, IntPtr.Zero, IntPtr.Zero); }
}
'@
$KEY = 'KeyFallback1'
function Log-Has([int]$id, [string]$pat) { return @((Mod-Log $id) | ? { $_ -match $pat }).Count -gt 0 }
function Log-Count([int]$id, [string]$pat) { return @((Mod-Log $id) | ? { $_ -match $pat }).Count }
function Show-Log([int]$id, [string]$pat, [int]$max = 12) { foreach ($l in @((Mod-Log $id) | ? { $_ -match $pat } | Select-Object -First $max)) { $l = $l.Substring([Math]::Min(24, $l.Length)); Say "      log[$id]: $($l.Substring(0, [Math]::Min(210, $l.Length)))" } }
function Host-Up([int]$id, [int]$port = 28015) { $r = Tc $id "host $port key=$KEY"; return (Wait-State $id 'hosting-waiting' 20) }
function Join-Guest([int]$id, [string]$addr = '127.0.0.1:28015', [string]$key = $KEY, [int]$sec = 25) { $r = Tc $id "join $addr $key"; return (Wait-State $id 'joined' $sec) }
function Listeners([int]$id) { @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }) }
# environment variables that live-lib24's Start-Zar does not know: set for this process around the start, then restored (the child inherits them)
function With-Env([hashtable]$extra, [scriptblock]$body) {
    $old = @{}; foreach ($k in $extra.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k, 'Process'); [Environment]::SetEnvironmentVariable($k, [string]$extra[$k], 'Process') }
    try { return (& $body) } finally { foreach ($k in $extra.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k], 'Process') } }
}
function Boot-E([hashtable]$extra, [hashtable]$env2 = @{}, [int]$wait = 8) { return (With-Env $extra { Boot $env2 $wait }) }
function Start-E([hashtable]$extra, [hashtable]$env2 = @{}) { return (With-Env $extra { Start-Zar $env2 }) }
function Boxes([int]$id) { @([ZWB]::Windows([uint32]$id) | ? { $_ -match '^\d+\|#32770\|' }) }
function Game-Title([int]$id) {      # the game window's title even while a message box is open (the box can become the process's "main window")
    $w = [ZWB]::Windows([uint32]$id) | ? { $_ -match '^\d+\|[^|]+\|visible\|.+' -and $_ -notmatch '^\d+\|#32770\|' } | % { ($_ -split '\|', 4)[3] } | Select-Object -First 1
    if ($w) { return $w }; return (Title $id)
}
function Wait-Box([int]$id, [int]$sec) { $t0 = Get-Date; while (((Get-Date) - $t0).TotalSeconds -lt $sec) { $b = @(Boxes $id); if ($b.Count) { return $b }; Start-Sleep -Milliseconds 500 }; return @() }
function Close-Box([int]$id) { if (-not $script:mine.Contains($id)) { throw "PID $id is not mine" }; foreach ($b in (Boxes $id)) { [ZWB]::Close([long](($b -split '\|')[0])) } }
function Shown([int]$id) { return @(Mod-Log $id | ? { $_ -match 'MSG shown \([^)]*\): "(.*)"\s*$' } | % { $Matches[1] }) }
function Told([int]$id) { return @(Game-Log $id | ? { $_ -match 'told the player: (.*)$' } | % { $Matches[1].Trim() }) }
function Seq-Ok([string[]]$got, [string[]]$want) { if ($got.Count -ne $want.Count) { return $false }; for ($i = 0; $i -lt $got.Count; $i++) { if ($got[$i] -cnotmatch $want[$i]) { return $false } }; return $true }      # $want = one regex per expected text (player names are all the game's own player name on this PC)
function Wait-Cond([scriptblock]$cond, [int]$sec) { $t0 = Get-Date; while (((Get-Date) - $t0).TotalSeconds -lt $sec) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 700 }; return $false }
function Selftest([int]$id, [string]$key) { return @(Mod-Log $id | ? { $_ -match "MSG SELFTEST tr_format\($key\).*-> ""(.*)""" } | % { $Matches[1] }) }
$JOIN3 = '^MULTIPLAYER: .+ joined - 3 players$'; $LEFT2 = '^MULTIPLAYER: .+ left - 2 players$'
try {
    Say "=== fallbacks live test $(Get-Date -Format s)  sections: $($Section -join ',') ==="
    if ($Section -contains 'v') {
        Say '--- (v) game version differs (ZAR_FORCE_VERSION_FAIL=1): inactive, ONE message box that does not block, marker, nothing hooked ---'
        # ZAR_FORCE_VERSION_FAIL is one of the variables live-lib24's Start-Zar knows: it goes in with the other ZAR_* values
        # v1: start-time host
        $H = Start-Zar @{ ZAR_FORCE_VERSION_FAIL = '1'; ZAR_ROLE = 'host'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'VHOST' }
        Ok (Wait-Window $H 90) '(v1) start-time host: game window appeared (start-up not blocked)'
        $b = @(Wait-Box $H 40); Say "      message box: $($b -join ' || ')"
        Ok ($b.Count -eq 1 -and $b[0] -match 'multiplayer mod inactive') '(v1) exactly ONE message box, titled "... multiplayer mod inactive"'
        Ok ((Get-Process -Id $H).Responding) '(v1) the game window is responding while the box is open (not blocked)'
        Ok ((Game-Title $H) -match '\[VHOST\] mod inactive: game version differs') "(v1) window title: $(Game-Title $H)"
        Ok (Test-Path $marker) '(v1) version-notice.txt marker written (inside the throwaway copy)'; if (Test-Path $marker) { Say "      marker: $((Get-Content $marker -Raw).Trim())" }
        Show-Log $H 'VERSION|DEBUG' 6
        Ok ((Log-Has $H 'VERSION: the game''s code differs .* INACTIVE') -and (Log-Has $H 'VERSION notice: showing the message box once')) '(v1) log: INACTIVE + the box was shown once'
        Ok (-not (Log-Has $H 'MH_Initialize|hook lockstep|control channel started|DLL public listener|DLL data listener|DLL control listener|FRONT:')) '(v1) log: no hook, no listener, no front door'
        Ok (@(Sockets $H | ? { $_.State -in 'Listen', 'Established', 'SynSent' }).Count -eq 0) '(v1) no listener / connection in the process'
        Close-Box $H; Ok (Wait-Cond { Log-Has $H 'VERSION notice: message box closed' } 10) '(v1) the box (owned by the process this script started) was closed with WM_CLOSE; the mod logged "message box closed"'
        Ok ((@(Boxes $H)).Count -eq 0) '(v1) no box left'
        Stop-Mine $H; Start-Sleep -Seconds 2
        # v1b: second start with the same game exe: no second box
        $H2 = Start-Zar @{ ZAR_FORCE_VERSION_FAIL = '1'; ZAR_ROLE = 'host'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'VHOST' }
        Ok (Wait-Window $H2 90) '(v1b) second start: window appeared'; Start-Sleep -Seconds 12
        Ok ((@(Boxes $H2)).Count -eq 0) '(v1b) NO second message box'
        Ok (Log-Has $H2 'VERSION notice: already shown for this game version') '(v1b) log: already shown for this game version'
        Ok ((Game-Title $H2) -match 'mod inactive: game version differs') '(v1b) the title still says it'
        Stop-Mine $H2; Start-Sleep -Seconds 2
        # v2: start-time guest: no reachability check, no slot request
        $G = Start-Zar @{ ZAR_FORCE_VERSION_FAIL = '1'; ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'VGUEST' }
        Ok (Wait-Window $G 90) '(v2) start-time guest: window appeared'; Start-Sleep -Seconds 10
        Ok ((Game-Title $G) -match '\[VGUEST\] mod inactive: game version differs') "(v2) guest title: $(Game-Title $G)"
        Ok (-not (Log-Has $G 'REACH:|SOLO:|SLOT:')) '(v2) guest: no reachability check, no solo decision, no slot request (the --coop-join argument is withdrawn: see the VERSION line)'
        Ok (Log-Has $G 'VERSION: the game''s code differs') '(v2) guest log: INACTIVE'
        Ok (@(Sockets $G | ? { $_.State -in 'Listen', 'Established', 'SynSent' }).Count -eq 0) '(v2) guest: no socket at all'
        Stop-Mine $G; Start-Sleep -Seconds 2
        # v3: role = menu. Marker removed first so that the box is shown again
        Remove-Item $marker -ErrorAction SilentlyContinue
        $M = Start-Zar @{ ZAR_FORCE_VERSION_FAIL = '1' }
        Ok (Wait-Window $M 90) '(v3) role = menu: window appeared'; $b = @(Wait-Box $M 40); Say "      message box: $($b -join ' || ')"
        Ok ($b.Count -eq 1 -and $b[0] -match 'multiplayer mod inactive') '(v3) role = menu: exactly ONE message box'
        Ok ((Get-Process -Id $M).Responding) '(v3) role = menu: the game window responds while the box is open'
        Ok (Test-Path $marker) '(v3) marker written again'
        Show-Log $M 'VERSION|MENU|DEBUG' 6
        Ok ((Log-Has $M 'DEBUG: ZAR_FORCE_VERSION_FAIL=1') -and (Log-Has $M 'VERSION: .*INACTIVE \(role menu: every API call is refused')) '(v3) log: role menu is INACTIVE, every API call refused'
        Ok (-not (Log-Has $M 'MH_Initialize=|OVL INSTALLED|MSG enabled|MENU: session machinery|MENU idle')) '(v3) log: no hook installed (no MH_Initialize, no overlay, no message hook)'
        Close-Box $M; Start-Sleep -Seconds 1
        $pipe = Test-Path "\\.\pipe\zar-multiplayer-test-$M"; Say "      debug pipe present in the inactive menu mod: $pipe"
        if ($pipe) {
            $rc = Tc $M 'host 28015 key=KeyFallback1'; Say "      host call answered: $(($rc -split "`n")[0])"; Start-Sleep -Seconds 1; $s = St $M; Say "      state: $(($s['_text'] -split "`n")[0])"
            Ok ($rc -match 'version-differs' -and $s['state'] -ne 'hosting-waiting' -and $s['state'] -ne 'hosting') '(v3) the API refuses to host: version-differs, nothing is hosting'
        } else { Say '      (no debug pipe: the API cannot be called at all)' }
        Ok (@(Sockets $M | ? { $_.State -in 'Listen', 'Established', 'SynSent' }).Count -eq 0) '(v3) role = menu: no listener / connection in the process'
        Stop-Mine $M; Start-Sleep -Seconds 2
        Remove-Item $marker -ErrorAction SilentlyContinue
    }
    if ($Section -contains 'f') {
        Say '--- (f) panel fall-backs: ZAR_OVERLAY=0, ZAR_FORCE_OVERLAY_FAIL=verify | shader: the co-op API still hosts and joins ---'
        foreach ($case in @(@{ n = 'overlay=0'; e = @{ ZAR_OVERLAY = '0' } }, @{ n = 'force-fail=verify'; e = @{ ZAR_FORCE_OVERLAY_FAIL = 'verify' } }, @{ n = 'force-fail=shader'; e = @{ ZAR_FORCE_OVERLAY_FAIL = 'shader' } })) {
            $n = $case.n; Say "  -- $n"
            $A = Boot $case.e 6; $B = Boot $case.e 6
            if ($n -eq 'force-fail=shader') { $null = Wait-Ovl $A { param($x) $x.state -eq 'failed' } 20; $null = Wait-Ovl $B { param($x) $x.state -eq 'failed' } 20 }
            $o = Ovl $A; Say "      ovl A: state=$($o.state) why=$($o.why)  title: $(Title $A)"
            if ($n -eq 'overlay=0') {
                Ok ($o.state -notin 'active', 'pending', 'failed') "($n) no overlay is active (the pipe's ovl report publishes nothing when overlay = 0): state='$($o.state)'"
                Ok ((Log-Has $A 'OVL overlay = 0 \(') -and -not (Log-Has $A 'OVL INSTALLED|OVL Present hook installed')) "($n) log: panel OFF, no event hook, no Present hook"
                Ok ((Title $A) -notmatch 'multiplayer panel') "($n) title has no panel note: $(Title $A)"
            } else {
                Ok ($o.state -eq 'failed') "($n) overlay state is failed: $($o.state)"
                if ($n -eq 'force-fail=verify') {
                    Ok ($o.why -match 'forced verification failure') "($n) reason: $($o.why)"
                    Ok (Log-Has $A 'OVL VERIFICATION FAILED \(forced for tests\): the panel stays off') "($n) log says so"
                } else {
                    Ok (Log-Has $A 'OVL DISABLED for this session') "($n) log: overlay DISABLED for this session (shader failure at the first frame)"
                    Show-Log $A 'OVL' 6
                }
                Ok ((Title $A) -match '\[multiplayer panel: overlay off - press the hotkey for help\]') "($n) title says the panel is off: $(Title $A)"
            }
            Ok ((St $A)['state'] -eq 'idle') "($n) the API is idle and ready: $((St $A)['state'])"
            $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') "($n) hosting through the debug pipe works: $($s['state'])"
            $s = Join-Guest $B; Ok ($s['state'] -eq 'joined') "($n) joining through the debug pipe works: $($s['state'])"
            $sa = Wait-State $A 'hosting' 15 2; Ok ($sa['players'] -eq '2') "($n) host sees 2 players: $($sa['players'])"
            Ok (-not (Log-Has $A 'EXCEPTION') -and -not (Log-Has $B 'EXCEPTION')) "($n) no EXCEPTION in either log"
            Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Start-Sleep -Seconds 1; Stop-All; Start-Sleep -Seconds 2
        }
    }
    if ($Section -contains 'm') {
        Say '--- (m) in-game notices against the real game: 2 players (nothing added), then host + 2 guests, one leaves ---'
        $XE = @{ ZAR_MSG_SELFTEST = '1' }
        $A = Boot-E $XE @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $B = Boot-E $XE @{} 6; $s = Join-Guest $B; Ok ($s['state'] -eq 'joined') "guest 1 joined: $($s['state'])"
        $sa = Wait-State $A 'hosting' 15 2; Ok ($sa['players'] -eq '2') "host sees 2 players: $($sa['players'])"
        Start-Sleep -Seconds 10
        foreach ($x in @(@($A, 'host'), @($B, 'guest 1'))) {
            $id = $x[0]; $w = $x[1]
            Ok ((Shown $id).Count -eq 0) "(p) ${w}: no notice shown by the mod with 2 players"
            Ok (-not (Log-Has $id 'MSG roster summary|MSG status line')) "(p) ${w}: no roster summary, no status-line substitution"
            $st = @(Selftest $id 'coop.status.connected'); $gb = @(Selftest $id 'globe.coop_connected'); Say "      $w self-test lines: '$($st[-1])' / '$($gb[-1])'"
            # the self-test (ZAR_MSG_SELFTEST) runs only when the roster / latency table changed: a guest in a 2-player session gets neither, so its lines are checked with 3 players below
            if ($id -eq $A) {
                Ok ($st.Count -ge 1 -and $st[-1] -ceq 'CO-OP  with Test  42 ms') "(p) ${w}: the game's own in-game line through the real tr_format, byte for byte"
                Ok ($gb.Count -ge 1 -and $gb[-1] -ceq 'Test  CONNECTED') "(p) ${w}: the green box text is exactly the game's own"
            }
            Ok (Log-Has $id 'MSG main-thread hook: first frame in screen mode') "(p) ${w}: the main-thread hook fired"
        }
        Ok (@(Told $A | ? { $_ -match '^MULTIPLAYER:' }).Count -eq 0) '(p) the host GAME''s log has no mod notice (the game announces its one partner itself)'
        Say "      host game 'told the player': $((Told $A) -join ' | ')"
        $C = Boot-E $XE @{} 6; $s = Join-Guest $C; Ok ($s['state'] -eq 'joined') "guest 2 joined: index $($s['my_index'])"
        $sa = Wait-State $A 'hosting' 15 3; Ok ($sa['players'] -eq '3') "host sees 3 players: $($sa['players'])"
        $null = Wait-Cond { (Log-Has $A 'MSG roster summary') -and (Log-Has $B 'MSG roster summary') -and (Log-Has $C 'MSG roster summary') } 45
        Start-Sleep -Seconds 3
        foreach ($id in $A, $B, $C) { Show-Log $id 'MSG shown|MSG roster summary' 4 }
        Ok (Seq-Ok (Shown $A) @($JOIN3)) "(m) host: exactly one join notice (MULTIPLAYER: NAME joined - 3 players): $((Shown $A) -join ' | ')"
        Ok (Seq-Ok (Shown $B) @($JOIN3)) "(m) guest 1: the same notice: $((Shown $B) -join ' | ')"
        $sc = @(Shown $C); Ok ($sc.Count -eq 1 -and $sc[0] -cmatch '^MULTIPLAYER: joined as Guest 2 - host .+, 3 players$') "(m) guest 2: its own join notice: $($sc -join ' | ')"
        $toldA = @(Told $A | ? { $_ -match '^MULTIPLAYER: .* - ' }); Say "      host game 'told the player': $((Told $A) -join ' | ')"
        $toldJ = @($toldA | ? { $_ -match 'joined - 3 players$' }); $shownA = @(Shown $A)
        Ok ((Seq-Ok $toldJ @($JOIN3)) -and $shownA.Count -ge 1 -and $toldJ.Count -ge 1 -and $toldJ[0] -ceq $shownA[0]) "(m) the host GAME's own log carries the very same join notice (told the player: '$($toldJ -join ' | ')'), once"
        foreach ($x in @(@($A, 'host'), @($B, 'guest 1'), @($C, 'guest 2'))) {
            $id = $x[0]; $w = $x[1]; $sm = @(Mod-Log $id | ? { $_ -match 'MSG roster summary \([^)]*\): "(.*)"' } | % { $Matches[1] })
            Ok ($sm.Count -ge 1 -and $sm[-1] -cmatch '^MULTIPLAYER: 3 players - .+ \(host\), .+, .+$') "(m) ${w}: roster summary on the menu line, host first: $($sm[-1])"
            $st = @(Selftest $id 'coop.status.connected'); $gb = @(Selftest $id 'globe.coop_connected')
            Ok ($st.Count -ge 2 -and $st[-1] -cmatch '^CO-OP  with .+  42 ms$' -and $st[-1] -cne 'CO-OP  with Test  42 ms') "(m) ${w}: with 3 players the in-game line is substituted (real tr_format): '$($st[-1])'"
            Ok ($gb.Count -ge 1 -and @($gb | ? { $_ -cne 'Test  CONNECTED' }).Count -eq 0) "(m) ${w}: the green box text stays exactly the game's own in all $($gb.Count) samples"
            Ok (-not (Log-Has $id 'MSG disabled|MSG DISABLED|EXCEPTION')) "(m) ${w}: no MSG failure / exception"
        }
        Ok (@(Told $A | ? { $_ -match '^MULTIPLAYER: 3 players - ' }).Count -ge 1) '(m) the host GAME''s log carries the roster summary as "told the player"'
        Ok (Log-Has $A 'LAT table \(host') '(m) host: latency table present'
        Ok ((Log-Has $B 'LAT table received') -and (Log-Has $C 'LAT table received')) '(m) both guests received the host''s latency table'
        # guest 2 leaves: leave notice, roster update
        Tc $C 'leave' | Out-Null; $null = Wait-State $C 'idle' 15; $sa = Wait-State $A 'hosting' 15 2; Ok ($sa['players'] -eq '2') "(m) guest 2 left: host sees $($sa['players']) players"
        $null = Wait-Cond { (Shown $A).Count -ge 2 -and (Shown $B).Count -ge 2 } 30
        Ok (Seq-Ok (Shown $A) @($JOIN3, $LEFT2)) "(m) host: join then leave notice in order: $((Shown $A) -join ' | ')"
        Ok (Seq-Ok (Shown $B) @($JOIN3, $LEFT2)) "(m) guest 1: join then leave notice in order: $((Shown $B) -join ' | ')"
        Ok (Log-Has $A 'ROSTER 2 player') '(m) host roster updated to 2 players'
        Ok (Seq-Ok @(Told $A | ? { $_ -match '(joined|left) - \d players$' }) @($JOIN3, $LEFT2)) '(m) the host GAME''s log: both notices, same order'
        Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Start-Sleep -Seconds 1; Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'o') {
        Say '--- (o) messages = 0 (ZAR_MESSAGES=0): host + 2 guests, no notice, no summary, no status-line change ---'
        $XE = @{ ZAR_MESSAGES = '0'; ZAR_MSG_SELFTEST = '1' }
        $A = Boot-E $XE @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $B = Boot-E $XE @{} 6; $s = Join-Guest $B; Ok ($s['state'] -eq 'joined') 'guest 1 joined'
        $C = Boot-E $XE @{} 6; $s = Join-Guest $C; Ok ($s['state'] -eq 'joined') 'guest 2 joined'
        $sa = Wait-State $A 'hosting' 15 3; Ok ($sa['players'] -eq '3') "host sees 3 players (the session itself is unaffected): $($sa['players'])"
        Start-Sleep -Seconds 20
        foreach ($x in @(@($A, 'host'), @($B, 'guest 1'), @($C, 'guest 2'))) {
            $id = $x[0]; $w = $x[1]; Show-Log $id 'MSG' 4
            Ok (Log-Has $id 'MSG disabled \(messages = 0') "(o) ${w}: log says MSG disabled by the switch"
            Ok (-not (Log-Has $id 'MSG shown|MSG roster summary|MSG status line|MSG enabled|MSG SELFTEST')) "(o) ${w}: nothing shown, no summary, no status-line substitution, no status-line hook enabled"
            Ok (-not (Log-Has $id 'EXCEPTION')) "(o) ${w}: no exception"
        }
        Ok (@(Told $A | ? { $_ -match '^MULTIPLAYER:' }).Count -eq 0) '(o) the host GAME''s log has no mod notice'
        Tc $C 'leave' | Out-Null; Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Start-Sleep -Seconds 1; Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'k') {
        Say '--- (k) wrong password at start time: the guest''s notice, nothing on the host ---'
        $H = Boot @{ ZAR_ROLE = 'host'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'KHOST' } 6
        $G = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_KEY = "wrong-$KEY"; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'KGUEST' } 14
        $sh = @(Shown $G); Say "      guest shown: $($sh -join ' | ')"
        Ok (Seq-Ok $sh @('MULTIPLAYER: host refused - wrong password')) '(k) guest: "MULTIPLAYER: host refused - wrong password" shown once'
        Ok ((Title $G) -match 'host refused: wrong key') "(k) guest title: $(Title $G)"
        Ok ((Shown $H).Count -eq 0) '(k) host: nothing shown'
        $both = ((Mod-Log $H) -join "`n") + ((Mod-Log $G) -join "`n"); Ok (-not $both.Contains("wrong-$KEY") -and -not $both.Contains($KEY)) '(k) neither mod log contains a password'
        Stop-All; Start-Sleep -Seconds 2
    }
}
finally {
    Stop-All; Start-Sleep -Seconds 2
    Say "=== RESULT: $($res.pass) passed, $($res.fail) failed, $($res.skip) skipped ==="
    $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); Say "game processes still running from the throwaway copy: $($left.Count)"
    if (-not $KeepCopy) { if ($left.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } else { Say "NOT deleting $gc : processes still running" } }
}
exit $(if ($res.fail) { 1 } else { 0 })
