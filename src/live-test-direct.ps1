# live-test-direct.ps1 (mod 21.1, development only): loop-back live tests of DIRECT mode - the host's ONE public TCP port (preamble "ZMPL", DOOR_PROTO 20, password check for every guest, the game's own listener
# on 127.0.0.1 only) with REAL game windows. This is the only live test of the internet-facing code (front door in zarhook.c, portmux.h, session.h). Sections: a b c d e f g h i j (see below).
# Usage: powershell -File src\live-test-direct.ps1 [-Section a,b] [-LoopbackOnly] [-KeepCopy]
#   -LoopbackOnly  the host is NOT opened to other PCs (no "lan"): nothing binds 0.0.0.0, so Windows Firewall never asks about the throwaway copy. The checks that need a 0.0.0.0 listener (a, h) then
#                  report SKIP instead of PASS; every other check is identical (the front door does not care which address it is bound to).
# Instances run from the THROWAWAY copy <repo>\gc (robocopy of the game copy + the DLLs of <repo>\out\build-dev (the development build); deleted afterwards), never from the Steam install and never from the game copy itself.
# They start in role = menu (or, for sections h and j, as a start-time host / guest through ZAR_* environment variables like the guest-zip flow) and are driven only by the debug pipe (ZAR_TEST_CONTROL=1) and by
# one posted Enter key to windows THIS script started (the welcome screen). "Other PCs" are exercised through 127.0.0.1 and 127.0.0.2 (a second source address). Logs: <repo>\logs\live\ (+ live-test-direct.txt).
param([string[]]$Section = @('a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j'), [switch]$LoopbackOnly, [switch]$KeepCopy)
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
. "$PSScriptRoot\live-lib24.ps1"
$ownLog = Join-Path $live 'live-test-direct.txt'; Set-Content $ownLog '' -Encoding ascii
function Say([string]$m) { Write-Host $m; Add-Content -Path (Join-Path $live 'live-results.txt') -Value $m; Add-Content -Path $ownLog -Value $m }
$res = @{ pass = 0; fail = 0; skip = 0 }
function Ok([bool]$c, [string]$m) { if ($c) { $res.pass++; Say "  PASS  $m" } else { $res.fail++; Say "  FAIL  $m" } }
function Skip([string]$m) { $res.skip++; Say "  SKIP  $m" }
Add-Type -TypeDefinition @'
using System; using System.Net; using System.Net.Sockets; using System.Threading;
// a stand-in for a host that is not this mod (an old mod version whose game answers a mod preamble with a close): accepts connections on 127.0.0.1:port and closes each one at once
public class CloseListener {
    TcpListener l; Thread t; volatile bool stop; public int Accepted;
    public void Start(int port) { l = new TcpListener(IPAddress.Loopback, port); l.Start(); t = new Thread(Run); t.IsBackground = true; t.Start(); }
    void Run() { while (!stop) { try { if (l.Pending()) { TcpClient c = l.AcceptTcpClient(); Accepted++; c.Close(); } else Thread.Sleep(20); } catch { } } }
    public void Stop() { stop = true; try { l.Stop(); } catch { } }
}
'@
$KEY = 'KeyDirect01'
$LAN = if ($LoopbackOnly) { '' } else { 'lan' }
function Listeners([int]$id) { @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }) }
function Join-Guest([int]$id, [string]$addr, [string]$key = $KEY, [int]$sec = 25) { $r = Tc $id "join $addr $key"; $s = Wait-State $id 'joined' $sec; return $s }
function Host-Up([int]$id, [string]$extra = "$LAN key=$KEY", [int]$port = 28015) { $r = Tc $id "host $port $($extra.Trim())"; return (Wait-State $id 'hosting-waiting' 20) }
function Log-Has([int]$id, [string]$pat) { return @((Mod-Log $id) | ? { $_ -match $pat }).Count -gt 0 }
function Log-Lines([int]$id, [string]$pat, [int]$max = 12) { return @((Mod-Log $id) | ? { $_ -match $pat } | Select-Object -First $max | % { $_.Substring([Math]::Min(24, $_.Length)) }) }
function Show-Log([int]$id, [string]$pat, [int]$max = 12) { foreach ($l in (Log-Lines $id $pat $max)) { Say "      log[$id]: $($l.Substring(0, [Math]::Min(210, $l.Length)))" } }
# a raw TCP client (optionally from another loop-back source address): sends the bytes, waits up to waitMs for the host to close it; returns what happened
function Raw([int]$port, [byte[]]$bytes, [int]$waitMs = 6000, [string]$src = '') {
    $s = New-Object Net.Sockets.Socket([Net.Sockets.AddressFamily]::InterNetwork, [Net.Sockets.SocketType]::Stream, [Net.Sockets.ProtocolType]::Tcp)
    try {
        if ($src) { $s.Bind((New-Object Net.IPEndPoint([Net.IPAddress]::Parse($src), 0))) }
        $s.ReceiveTimeout = 200; $s.Connect([Net.IPAddress]::Loopback, $port); if ($bytes -and $bytes.Length) { [void]$s.Send($bytes) }
        $t0 = Get-Date; $got = New-Object Collections.Generic.List[byte]; $closed = $false; $buf = New-Object byte[] 256
        while (((Get-Date) - $t0).TotalMilliseconds -lt $waitMs) {
            try { $n = $s.Receive($buf); if ($n -eq 0) { $closed = $true; break }; for ($i = 0; $i -lt $n; $i++) { $got.Add($buf[$i]) } }
            catch [Net.Sockets.SocketException] { if ($_.Exception.SocketErrorCode -eq 'TimedOut') { continue }; $closed = $true; break }
        }
        return @{ closed = $closed; ms = [int]((Get-Date) - $t0).TotalMilliseconds; got = $got.ToArray() }
    } finally { $s.Close() }
}
function Hex([byte[]]$b) { return (($b | % { $_.ToString('x2') }) -join ' ') }
# preambles (portmux.h): tag(4) | protocol u16 little endian | type u8 (1 control, 2 data) | 0   [+ nonce u64 for data]
function Pre-Ctl([string]$tag = 'ZMPL', [int]$proto = 20) { return [byte[]](@([Text.Encoding]::ASCII.GetBytes($tag)) + @(($proto -band 255), ($proto -shr 8), 1, 0)) }
function Pre-Data([uint64]$nonce) { $n = [BitConverter]::GetBytes($nonce); return [byte[]](@([Text.Encoding]::ASCII.GetBytes('ZMPL')) + @(20, 0, 2, 0) + $n) }
function Stream-Of([string[]]$lines, [string]$kind, [string]$sock) {      # concatenated data of untruncated calls (stops at the first truncated one): "send"/"recv" lines of the debug log for one socket
    $b = New-Object Collections.Generic.List[byte]
    foreach ($l in $lines) { if ($l -match " $kind sock=$sock req=\d+ res=(\d+)(?: err=\d+)? .*?data=([0-9a-f ]+)(\.\.\.\[truncated.*)?$") { if ($Matches[3]) { break }; foreach ($h in ($Matches[2].Trim() -split ' ')) { if ($h) { $b.Add([Convert]::ToByte($h, 16)) } } } }
    return $b.ToArray()
}
function Players([int]$id) { $s = St $id; return @{ state = $s['state']; players = $s['players']; fail = $s['fail'] } }
# the shape of a host's listeners: returns the port of the game's own (internal) listener
function Check-Listeners([int]$id, [string]$tag) {
    $lis = Listeners $id; Say "      LISTEN ($tag, pid ${id}): $($lis -join '  ')"
    $nonlo = @($lis | ? { $_ -notmatch '^127\.' }); $lo = @($lis | ? { $_ -match '^127\.' }); $internal = @($lo | ? { $_ -ne '127.0.0.1:28015' })
    if ($LoopbackOnly) {
        Skip "($tag) exactly ONE non-loopback listener on 0.0.0.0:28015 (needs lan; run without -LoopbackOnly)"
        Ok ($nonlo.Count -eq 0 -and $lo -contains '127.0.0.1:28015') "($tag) loop-back host: the public listener is 127.0.0.1:28015 and nothing is bound to another address: $($lis -join ',')"
    } else {
        Ok ($nonlo.Count -eq 1 -and $nonlo[0] -eq '0.0.0.0:28015') "($tag) exactly ONE non-loopback listener, on the session port: $($nonlo -join ',')"
    }
    Ok ($internal.Count -eq 1) "($tag) the game's own listener is on 127.0.0.1 only, on an internal port: $($internal -join ',')"
    if ($internal.Count -eq 1) { return [int](($internal[0] -split ':')[1]) } else { return 0 }
}
$standIn = $null
try {
    Say "=== direct-mode live test $(Get-Date -Format s)  sections: $($Section -join ',')  loopback-only: $([bool]$LoopbackOnly) ==="
    if ($Section -contains 'a' -or $Section -contains 'b') {
        Say '--- (a) one non-loopback listener, (b) host + 1 guest: right password, game logs, stream unaltered ---'
        $A = Boot @{ ZAR_DEBUG = '1' } 6
        $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') "host up (bind $(if ($LoopbackOnly) { '127.0.0.1' } else { '0.0.0.0' })): hosting-waiting"
        $null = Check-Listeners $A 'a'
        Show-Log $A 'FRONT: the game|DLL public listener' 4
        $B = Boot @{ ZAR_DEBUG = '1' } 6
        $s = Join-Guest $B '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') "(b) guest 1 joined with the right password: $($s['state'])"
        $sa = Wait-State $A 'hosting' 15 2; Ok ($sa['players'] -eq '2') "(b) host sees 2 players: $($sa['players'])"
        Start-Sleep -Seconds 3
        Show-Log $A 'FRONT|G1 relay|RELAY: S1|SESSION|SLOT|ROSTER' 14; Show-Log $B 'SLOT|GRX: |SESSION|ROSTER|POOL3 CTL: connected' 10
        Ok (Log-Has $A 'FRONT: guest 1''s data connection .* authenticated') '(b) host: guest 1 data connection passed the door (nonce bound to its authenticated control link)'
        Ok (Log-Has $A 'G1 relay: the host game accepted guest 1''s authenticated connection') '(b) host: the game accepted the substituted socket'
        Ok (-not (Log-Has $A 'reached the game''s internal listener')) '(b) host: no stray connection reached the game'
        $gl = Game-Log $A; Say "      host game log: $($gl.Count) lines"; foreach ($l in @($gl | ? { $_ -match 'guest|join|link|coop|partner|connect' } | Select-Object -First 12)) { Say "      game[$A]: $l" }
        Ok (@($gl | ? { $_ -match 'joined|connected|guest' }).Count -gt 0) '(b) the host game logged a normal guest session'
        # unaltered stream: what the guest's game sent == what the host game received; what the host game sent == what the guest's game received (debug captures, game-level bytes, up to the first truncated call)
        $hl = Mod-Log $A; $gl2 = Mod-Log $B
        $s1 = ($hl | ? { $_ -match 'RELAY: S1 \(host<->guest1\) = socket (\d+)' } | Select-Object -First 1) -replace '.*socket (\d+).*', '$1'
        $rx = ($gl2 | ? { $_ -match 'GRX: game socket (\d+) is' } | Select-Object -First 1) -replace '.*game socket (\d+) is.*', '$1'
        Say "      host S1 socket $s1, guest game socket $rx"
        $g2h = Stream-Of $gl2 'send' $rx; $h_in = Stream-Of $hl 'recv' $s1; $n1 = [Math]::Min($g2h.Length, $h_in.Length)
        $same1 = $n1 -gt 0 -and (Hex $g2h[0..($n1 - 1)]) -eq (Hex $h_in[0..($n1 - 1)])
        Ok $same1 "(b) guest->host: the first $n1 bytes the guest's game sent are identical to what the host game received (nothing of the preamble reached the game)"
        $h2g = Stream-Of $hl 'send' $s1; $g_in = Stream-Of $gl2 'recv' $rx; $n2 = [Math]::Min($h2g.Length, $g_in.Length)
        $same2 = $n2 -gt 0 -and (Hex $h2g[0..($n2 - 1)]) -eq (Hex $g_in[0..($n2 - 1)])
        Ok $same2 "(b) host->guest: the first $n2 bytes the host game sent are identical to what the guest's game received"
        $log = ((Mod-Log $A) + (Mod-Log $B)) -join "`n"; Ok ($log -notmatch $KEY) 'neither mod log contains the password'
        Save-GameLogs
        Tc $B 'leave' | Out-Null; $null = Wait-State $B 'idle' 15; Tc $A 'leave' | Out-Null; $null = Wait-State $A 'idle' 15
        Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'c') {
        Say '--- (c) host + 2 and host + 4: slots, rosters, notices, latency table, a guest leaving and rejoining ---'
        $A = Boot @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $G = @{}
        foreach ($n in 'B', 'C', 'D', 'E') { $id = Boot @{} 5; $G[$n] = $id; $s = Join-Guest $id '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') "guest $n joined (index $($s['my_index']))"; Say "      guest $n my_index=$($s['my_index']) players=$($s['players'])"
            if ($n -eq 'C') { $sa = Wait-State $A 'hosting' 15 3; Ok ($sa['players'] -eq '3') "host + 2: host sees 3 players: $($sa['players'])" } }
        $sa = Wait-State $A 'hosting' 15 5; Ok ($sa['players'] -eq '5') "host + 4: host sees 5 players: $($sa['players'])"
        Ok ((St $G['B'])['my_index'] -eq '1' -and (St $G['C'])['my_index'] -eq '2' -and (St $G['D'])['my_index'] -eq '3' -and (St $G['E'])['my_index'] -eq '4') 'indices: B=1 (guest 1, the game seat) C=2 D=3 E=4 (relay seats)'
        Start-Sleep -Seconds 6
        Show-Log $A 'ROSTER|SESSION: control link|FRONT: data|FRONT: control|LAT table' 14
        Ok (@(Log-Lines $A 'ROSTER 5 player' 3).Count -gt 0) 'host log: roster with 5 players'
        Ok (Log-Has $A 'LAT table \(host') 'host log: latency table'
        Ok (Log-Has $G['E'] 'LAT table received') 'guest log: latency table received from the host'
        Ok (Log-Has $G['E'] 'ROSTER 5 player') 'guest log: roster with 5 players on a guest'
        Ok (Log-Has $A 'MSG shown.*joined') 'host: in-game join notices shown'
        # an extra guest leaves and rejoins (slot reused)
        Tc $G['D'] 'leave' | Out-Null; $null = Wait-State $G['D'] 'idle' 15; $sa = Wait-State $A 'hosting' 15 4; Ok ($sa['players'] -eq '4') "extra guest D left: host sees $($sa['players'])"
        $s = Join-Guest $G['D'] '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') "guest D re-joined: index $($s['my_index'])"; Ok ($s['my_index'] -eq '3') 'D got the lowest free index (3) again'
        $sa = Wait-State $A 'hosting' 15 5; Ok ($sa['players'] -eq '5') "host sees 5 players again: $($sa['players'])"
        Show-Log $A 'SESSION: control link|FRONT: data|closed' 10
        foreach ($k in 'E', 'D', 'C') { Tc $G[$k] 'leave' | Out-Null }; Start-Sleep -Seconds 2; Tc $G['B'] 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Start-Sleep -Seconds 2
        Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'd') {
        Say '--- (d) the FIRST guest with a wrong password is refused and the host game never sees a connection ---'
        $A = Boot @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $B = Boot @{} 5; $null = Tc $B "join 127.0.0.1:28015 WrongPass1"; $s = Wait-State $B 'failed' 20; Ok ($s['state'] -eq 'failed' -and $s['fail'] -eq 'wrong-key') "wrong password: guest state $($s['state']) / $($s['fail'])"
        Start-Sleep -Seconds 2; Show-Log $A 'FRONT|SESSION|SLOT|RELAY: S1|G1 relay' 10
        $pa = Players $A; Ok ($pa.state -eq 'hosting-waiting' -and $pa.players -eq '1') "host unchanged: $($pa.state) players=$($pa.players)"
        Ok (-not (Log-Has $A 'RELAY: S1') -and -not (Log-Has $A 'guest 1''s data connection') -and -not (Log-Has $A 'G1 relay: the host game accepted')) 'host mod log: no S1, no guest-1 data connection, the game accepted nothing'
        Ok (Log-Has $A 'presented a wrong/missing session key') 'host mod log: the wrong key was refused on the control connection'
        $gl = Game-Log $A; Ok (@($gl | ? { $_ -match 'joined|connected|Guest' }).Count -eq 0) "(d) the host GAME's own log shows no guest at all ($($gl.Count) lines)"; foreach ($l in @($gl | Select-Object -Last 6)) { Say "      game[$A]: $l" }
        $lis = @(Sockets $A | ? { $_.State -eq 'Established' }); Ok ($lis.Count -eq 0) "(d) no established TCP connection in the host process: $($lis.Count)"
        # a game WITHOUT the mod's door (an old guest's game, or anything else) dialling the public port: closed, the seat stays free
        $r = Raw 28015 ([byte[]](0, 0, 0, 40, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08)) 4000; Ok ($r.closed) "a game-like first frame (a game without the mod) on the public port is closed at once ($($r.ms) ms, $($r.got.Length) bytes answered)"
        Start-Sleep -Milliseconds 500; Ok (Log-Has $A 'FRONT: connection from loopback is not a mod connection \(bad preamble\)') '(d) host log: that connection was rejected at the door as "not a mod connection"'
        $s = Join-Guest $B '127.0.0.1:28015' $KEY; Ok ($s['state'] -eq 'joined') "the right password afterwards: guest 1 seat was never occupied: $($s['state'])"
        Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'e') {
        Say '--- (e) raw junk, a silent connection, a burst of 200 connections: the host stays up, real guests still join ---'
        $A = Boot @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $r = Raw 28015 ([Text.Encoding]::ASCII.GetBytes("GET / HTTP/1.1`r`nHost: x`r`n`r`n")) 5000; Ok ($r.closed -and $r.got.Length -eq 0) "HTTP junk: closed after $($r.ms) ms, nothing answered"
        $rnd = New-Object byte[] 200; (New-Object Random 7).NextBytes($rnd); $r = Raw 28015 $rnd 5000; Ok ($r.closed) "200 random bytes: closed after $($r.ms) ms"
        $r = Raw 28015 (Pre-Ctl 'ZMPL' 21) 5000; Ok ($r.closed -and $r.got.Length -eq 8 -and $r.got[6] -eq 1) "another protocol number (21): answered 'different mod version' ($(Hex $r.got)) and closed after $($r.ms) ms"
        $r = Raw 28015 (Pre-Data 0x1234567890abcdef) 5000; Ok ($r.closed -and $r.got.Length -eq 0) "data preamble with an unknown nonce: closed after $($r.ms) ms, nothing reached the game"
        $r = Raw 28015 (Pre-Ctl) 7000; Ok ($r.got.Length -eq 8 -and $r.got[6] -eq 0) "valid control preamble gets the ack ($(Hex $r.got)); then silent: closed after $($r.ms) ms (hello deadline)"
        $r = Raw 28015 ([byte[]]@()) 7000; Ok ($r.closed -and $r.ms -ge 2500 -and $r.ms -lt 5500) "silent connection: closed by the host after $($r.ms) ms (limit 3000)"
        Show-Log $A 'FRONT' 12
        $pa = Players $A; Ok ($pa.state -eq 'hosting-waiting') "host still hosting after the junk: $($pa.state)"
        # flood from ANOTHER source address (127.0.0.2) while a real guest joins from 127.0.0.1
        $flood = New-Object Collections.Generic.List[object]; $t0 = Get-Date; $okc = 0
        for ($i = 0; $i -lt 200; $i++) { try { $s2 = New-Object Net.Sockets.Socket([Net.Sockets.AddressFamily]::InterNetwork, [Net.Sockets.SocketType]::Stream, [Net.Sockets.ProtocolType]::Tcp); $s2.Bind((New-Object Net.IPEndPoint([Net.IPAddress]::Parse('127.0.0.2'), 0))); $s2.Connect([Net.IPAddress]::Loopback, 28015); if ($i % 2) { [void]$s2.Send([byte[]](0x47, 0x45, 0x54)) }; $flood.Add($s2); $okc++ } catch { } }
        Say "      opened $okc of 200 connections from 127.0.0.2 in $([int]((Get-Date) - $t0).TotalMilliseconds) ms (half silent, half 3 bytes of junk)"
        $B = Boot @{} 5; $t1 = Get-Date; $s = Join-Guest $B '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') "real guest joined from 127.0.0.1 while 127.0.0.2 floods: $($s['state']) after $([int]((Get-Date) - $t1).TotalSeconds) s"
        Start-Sleep -Seconds 4; foreach ($x in $flood) { try { $x.Close() } catch {} }
        Show-Log $A 'FRONT: connection from .* refused|FRONT summary' 6
        $pa = Players $A; Ok ($pa.state -eq 'hosting' -and $pa.players -eq '2') "host fine after the flood: $($pa.state) players=$($pa.players)"
        # flood from the SAME source address as the guests (127.0.0.1): the source is paused for ~10 s, an extra guest (C) that dials meanwhile retries and gets in afterwards
        $C = Boot @{} 5; $flood.Clear(); $t0 = Get-Date
        for ($i = 0; $i -lt 200; $i++) { try { $s2 = New-Object Net.Sockets.Socket([Net.Sockets.AddressFamily]::InterNetwork, [Net.Sockets.SocketType]::Stream, [Net.Sockets.ProtocolType]::Tcp); $s2.Connect([Net.IPAddress]::Loopback, 28015); if ($i % 2) { [void]$s2.Send([byte[]](0x47, 0x45, 0x54)) }; $flood.Add($s2) } catch { } }
        Say "      200 connections from 127.0.0.1 (the guests' own source address) in $([int]((Get-Date) - $t0).TotalMilliseconds) ms"
        $t1 = Get-Date; $null = Tc $C "join 127.0.0.1:28015 $KEY"; $s = Wait-State $C 'joined' 30; Say "      join during the same-source flood: $($s['state']) $($s['fail']) after $([int]((Get-Date) - $t1).TotalSeconds) s"
        if ($s['state'] -ne 'joined') { Start-Sleep -Seconds 12; $t1 = Get-Date; $null = Tc $C "join 127.0.0.1:28015 $KEY"; $s = Wait-State $C 'joined' 30; Say "      second attempt after the pause: $($s['state']) $($s['fail']) after $([int]((Get-Date) - $t1).TotalSeconds) s" }
        foreach ($x in $flood) { try { $x.Close() } catch {} }
        Ok ($s['state'] -eq 'joined') "(e) real extra guest joined (same-source flood: the source is paused ~10 s, then the guest gets in): $($s['state'])"
        Show-Log $A 'FRONT: connection from .* refused|FRONT summary|paused' 6
        $pa = Players $A; Ok ($pa.state -eq 'hosting' -and $pa.players -eq '3') "host stayed up: $($pa.state) players=$($pa.players)"
        $gl = Game-Log $A; Ok (@($gl | ? { $_ -match 'rror|xception|rash' }).Count -eq 0) 'host game log: no error lines'
        Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'f') {
        Say "--- (f) a plain connection straight to the game's internal loopback port (from this PC) ---"
        $A = Boot @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        $ip = Check-Listeners $A 'f'; Say "      the game's internal listener port: $ip"
        if ($ip -gt 0) {
            $r = Raw $ip ([Text.Encoding]::ASCII.GetBytes('hello')) 5000
            Ok ($r.closed) "(f) a local program on the game's internal port: accepted by the OS, closed by the mod's accept hook after $($r.ms) ms (no guest, no seat)"
            Start-Sleep -Seconds 1; Show-Log $A 'reached the game' 3
            Ok (Log-Has $A 'FRONT: a connection reached the game''s internal listener without the mod''s door') '(f) host log: the stray connection was logged and closed by the accept hook'
        } else { Ok $false '(f) no internal listener found' }
        $pa = Players $A; Ok ($pa.state -eq 'hosting-waiting' -and $pa.players -eq '1') "host unchanged: $($pa.state) players=$($pa.players)"
        $gl = Game-Log $A; Ok (@($gl | ? { $_ -match 'joined|connected|Guest' }).Count -eq 0) '(f) the host game logged no guest'
        $B = Boot @{} 5; $s = Join-Guest $B '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') "a real guest still joins afterwards: $($s['state'])"
        Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'g') {
        Say '--- (g) version mismatches: a mod 19 peer (old preamble ZCOP), another protocol number, a guest forced to another protocol, a host that is not this mod ---'
        $A = Boot @{} 6; $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'host up'
        # NOTE: no old mod binaries are kept, so the old peer is a raw socket sending the exact bytes mod 19 sent: "ZCOP", protocol 19 (u16 LE), type 1 (control), 0
        $old = Pre-Ctl 'ZCOP' 19; Say "      old preamble bytes: $(Hex $old)"
        $r = Raw 28015 $old 5000; Ok ($r.closed -and $r.got.Length -eq 0) "(g) old mod preamble (ZCOP, protocol 19): closed without an answer after $($r.ms) ms"
        Start-Sleep -Milliseconds 800; Show-Log $A 'FRONT' 6
        Ok (Log-Has $A 'FRONT: connection from loopback uses the OLD mod preamble \(mod 19\.0 or older; this host runs mod 22.0, protocol 20\)') '(g) host log: the OLD mod preamble line (mod 19.0 or older; this host mod 21.0, protocol 20)'
        $pa = Players $A; Ok ($pa.state -eq 'hosting-waiting' -and $pa.players -eq '1') "(g) old peer on the host: closed, no seat taken: $($pa.state) players=$($pa.players)"
        $r = Raw 28015 (Pre-Ctl 'ZMPL' 21) 5000; Ok ($r.closed -and $r.got.Length -eq 8 -and $r.got[6] -eq 1 -and $r.got[4] -eq 20) "(g) ZMPL with protocol 21: answered 'version differs' with the host's protocol 20 ($(Hex $r.got))"
        Ok (Log-Has $A 'FRONT: connection from loopback uses mod protocol 21 \(this host: 20\): told ''different mod version'' and closed') '(g) host log: protocol 21 told "different mod version"'
        # a real guest whose mod claims another protocol number (development switch ZAR_FORCE_PROTO): it reads the host's 'version differs' answer
        $G3 = Boot @{ ZAR_FORCE_PROTO = '21' } 5; $null = Tc $G3 "join 127.0.0.1:28015 $KEY"; $s = Wait-State $G3 'failed' 20
        Ok ($s['state'] -eq 'failed' -and $s['fail'] -eq 'host-version') "(g) guest with protocol 21: 'host uses a different mod version' ($($s['state']) / $($s['fail']))"
        Show-Log $G3 'SLOT' 4
        $pa = Players $A; Ok ($pa.state -eq 'hosting-waiting' -and $pa.players -eq '1') "(g) host unaffected: $($pa.state) players=$($pa.players)"
        Tc $A 'leave' | Out-Null; Stop-All; Start-Sleep -Seconds 2
        # a guest dialling something that is not this mod (stand-in for a host of an older mod version, whose game closes on a mod preamble): fails fast as 'not a compatible host'
        $standIn = New-Object CloseListener; $standIn.Start(28015)
        $G = Boot @{} 6; $t0 = Get-Date; $null = Tc $G "join 127.0.0.1:28015 $KEY"; $s = Wait-State $G 'failed' 20; $dt = [int]((Get-Date) - $t0).TotalMilliseconds
        Ok ($s['state'] -eq 'failed' -and $s['fail'] -eq 'not-compatible') "(g) guest vs a non-mod listener: fails fast with 'not a compatible host' ($($s['state']) / $($s['fail']), $dt ms, $($standIn.Accepted) connection(s) accepted by the stand-in)"
        Ok (-not (Log-Has $G 'API: the host answered')) '(g) the guest''s game never joined (no game join call)'
        Show-Log $G 'SLOT|REACH|API' 8
        Stop-All; Start-Sleep -Seconds 1
        # a start-time guest (guest-zip flow) against the same listener: the start-up probe says so and the game starts solo (no --coop-join)
        $G2 = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_GAME_PORT = '28015'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'NONMODHOST' } 8
        Say "      start-time guest vs a non-mod listener: title '$(Title $G2)'"; Show-Log $G2 'REACH|SOLO|SLOT' 5
        Ok ((Log-Has $G2 'REACH: .*not a compatible host') -and (Log-Has $G2 'SOLO:')) '(g) start-time guest vs a non-mod listener: probe says not compatible, game starts solo (no --coop-join)'
        Stop-All; $standIn.Stop(); $standIn = $null; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'h') {
        Say '--- (h) start-time roles (role = host / guest through ZAR_* like the guest-zip flow) and run-time host / join / leave / role swap ---'
        $hostEnv = @{ ZAR_ROLE = 'host'; ZAR_GAME_PORT = '28015'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'HOSTZ' }; if (-not $LoopbackOnly) { $hostEnv['ZAR_BIND'] = '0.0.0.0' }
        $H = Boot $hostEnv 8
        Say "      start-time host title: $(Title $H)"; $lis = Listeners $H; Say "      LISTEN (start-time host): $($lis -join '  ')"
        $nonlo = @($lis | ? { $_ -notmatch '^127\.' })
        if ($LoopbackOnly) { Skip '(h) start-time host: exactly one non-loopback listener (needs ZAR_BIND=0.0.0.0; run without -LoopbackOnly)'; Ok ($nonlo.Count -eq 0 -and $lis -contains '127.0.0.1:28015') "(h) start-time host (no ZAR_BIND): public listener 127.0.0.1:28015, nothing non-loopback: $($lis -join ',')" }
        else { Ok ($nonlo.Count -eq 1 -and $nonlo[0] -eq '0.0.0.0:28015') "(h) start-time host: exactly one non-loopback listener: $($nonlo -join ',')" }
        Ok (@($lis | ? { $_ -match '^127\.' -and $_ -ne '127.0.0.1:28015' }).Count -eq 1) '(h) start-time host: the game listens on 127.0.0.1 only (one internal port)'
        Show-Log $H 'FRONT|ARGS|DLL public' 5
        $G = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_GAME_PORT = '28015'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'GUESTZ' } 10
        Start-Sleep -Seconds 4; Say "      start-time guest title: $(Title $G)"; Say "      start-time host title: $(Title $H)"
        Ok ((Title $G) -match 'joined as Guest 1') '(h) start-time guest joined as guest 1 (title)'; Ok ((Title $H) -match '2 players') '(h) start-time host shows 2 players (title)'
        Show-Log $H 'FRONT|G1 relay|SESSION' 8; Show-Log $G 'SLOT|REACH|SESSION' 6
        $G2 = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_GAME_PORT = '28015'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'GUESTY' } 10; Start-Sleep -Seconds 4
        Ok ((Title $G2) -match 'joined as Guest 2') "(h) a second start-time guest joined as an extra guest: $(Title $G2)"
        $W = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_GAME_PORT = '28015'; ZAR_KEY = 'WrongKey99'; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'BADKEY' } 10
        Ok ((Title $W) -match 'wrong key|refused') "(h) start-time guest with a wrong key: $(Title $W)"; Show-Log $W 'SLOT|SOLO|REACH' 4
        Stop-All; Start-Sleep -Seconds 3
        # run-time: host -> leave -> join -> leave -> host (role swap in one process)
        $A = Boot @{} 6; $B = Boot @{} 5
        $s = Host-Up $A; Ok ($s['state'] -eq 'hosting-waiting') 'run-time host A'
        $s = Join-Guest $B '127.0.0.1:28015'; Ok ($s['state'] -eq 'joined') 'B joined A'
        Tc $B 'leave' | Out-Null; $s = Wait-State $B 'idle' 15; Ok ($s['state'] -eq 'idle') 'B left'; $null = Wait-State $A 'idle' 15; $pa = Players $A; Say "      A after its only guest 1 left: $($pa.state) $($pa.fail) (the game ends the session when guest 1 leaves, as in v18)"
        $s = Host-Up $B "$LAN key=SwapKey123" 29015; Ok ($s['state'] -eq 'hosting-waiting') 'B now hosts on 29015 (role swap in the same process)'
        $lis = Listeners $B; Ok (@($lis | ? { $_ -notmatch '^127\.' }).Count -eq $(if ($LoopbackOnly) { 0 } else { 1 })) "B (second session in the same process): $(if ($LoopbackOnly) { 'no' } else { 'one' }) non-loopback listener: $($lis -join ' ')"
        $null = Tc $A 'join 127.0.0.1:29015 SwapKey123'; $s = Wait-State $A 'joined' 25; Ok ($s['state'] -eq 'joined') 'A (former host) joined B (role swap)'
        Tc $A 'leave' | Out-Null; $null = Wait-State $A 'idle' 15; Tc $B 'leave' | Out-Null; $null = Wait-State $B 'idle' 15
        $s = Host-Up $A "$LAN key=ThirdKey12"; Ok ($s['state'] -eq 'hosting-waiting') 'A hosts again (third session in the same process)'; $s = Join-Guest $B '127.0.0.1:28015' 'ThirdKey12'; Ok ($s['state'] -eq 'joined') 'B joined A again'
        Ok (@(Sockets $A | ? { $_.State -eq 'Listen' }).Count -eq 1) "A (third session) with a guest connected: only the public listener remains (the game closes its own listener once its guest is up): $((Listeners $A) -join ' ')"
        Tc $B 'leave' | Out-Null; Tc $A 'leave' | Out-Null; $null = Wait-State $A 'idle' 15; Start-Sleep -Seconds 1
        Ok (@(Sockets $A | ? { $_.State -eq 'Listen' }).Count -eq 0) 'A after leaving: no listening socket left'
        Stop-All; Start-Sleep -Seconds 2
    }
    if ($Section -contains 'i') {
        Say '--- (i) role = off is inert ---'
        $R = Start-Zar @{ ZAR_ROLE = 'off'; ZAR_TEST_CONTROL = '0' }; $null = Wait-Window $R 90; Start-Sleep -Seconds 8
        Ok ((Title $R) -notmatch 'co-op|MULTIPLAYER|HOST|GUEST') "role=off: title untouched: $(Title $R)"; Ok (-not (Test-Path "\\.\pipe\zar-multiplayer-test-$R")) 'role=off: no pipe'
        Ok (@(Sockets $R | ? { $_.State -eq 'Listen' }).Count -eq 0) 'role=off: no listening socket'
        Stop-Mine $R
    }
    if ($Section -contains 'j') {
        Say '--- (j) start-time guest while NO host is running: solo fallback, the notice, nothing hooked ---'
        $S = Boot @{ ZAR_ROLE = 'guest'; ZAR_HOST = '127.0.0.1'; ZAR_GAME_PORT = '28015'; ZAR_KEY = $KEY; ZAR_TEST_CONTROL = '0'; ZAR_LABEL = 'NOHOST' } 10
        Say "      title: $(Title $S)"; Show-Log $S 'REACH|SOLO|MSG shown' 6
        Ok ((Title $S) -match 'host not reachable - playing solo') "(j) title says 'host not reachable - playing solo'"
        # the probe retries a refused connection within its 1.5 s budget, so its last outcome is normally "no answer within the time limit"; "connection refused" is the other possible wording
        Ok ((Log-Has $S 'REACH: host 127\.0\.0\.1 port 28015: (no answer within the time limit|connection refused)') -and (Log-Has $S 'SOLO:')) '(j) log: the start-up probe found nothing on the port, the game starts solo (no --coop-join)'
        Ok (Log-Has $S 'MSG shown.*MULTIPLAYER: host not reachable - playing solo') '(j) the in-game notice "MULTIPLAYER: host not reachable - playing solo" was shown'
        Ok (-not (Log-Has $S 'SLOT:|POOL3 CTL: connected|control channel started')) '(j) no slot request / control channel (only the two message hooks exist)'
        Ok (@(Sockets $S | ? { $_.State -in 'Listen', 'Established', 'SynSent' }).Count -eq 0) '(j) no listener / connection in the process'
        Stop-Mine $S
    }
}
finally {
    Stop-All; if ($standIn) { $standIn.Stop() }
    Start-Sleep -Seconds 2
    Say "=== RESULT: $($res.pass) passed, $($res.fail) failed, $($res.skip) skipped ==="
    $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); Say "game processes still running from the throwaway copy: $($left.Count)"
    if (-not $KeepCopy) { if ($left.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } else { Say "NOT deleting $gc : processes still running" } }
}
exit $(if ($res.fail) { 1 } else { 0 })
