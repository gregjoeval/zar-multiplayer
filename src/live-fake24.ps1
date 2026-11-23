# live-fake24.ps1 (stage 24, mod 21.1, development only): the STEAM MODE end to end with REAL game windows on this PC against a FAKE Steam (test\fakesteam-hub.exe): host + 2 guests, joined by "Steam invites" that the hub
# delivers, the real front door / relay / game join code over the tunnel, the real panel snapshots. A real Steam account cannot connect to itself, so Steam itself is the one thing that is NOT real here.
# Runs ONLY from a throwaway copy (<repo>\gc, made from the game copy, deleted afterwards); the processes it starts are the only ones it stops. Never touches the Steam install.
param([switch]$KeepCopy)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot; $gc = Join-Path $root 'gc'; $build = $DevBuildDir; $hubExe = Join-Path $root 'src\test\fakesteam-hub.exe'
if (-not (Test-Path $hubExe)) { & $DefaultCc -DZAR_DEV -O1 -g0 -o $hubExe (Join-Path $root 'src\test\fakesteam-hub.c') -lws2_32 -lwinmm; if ($LASTEXITCODE -ne 0) { throw 'could not build the fake Steam hub' } }      # (git-ignored exe, built on first use)
if (@(Get-Process zombies-arent-real -ErrorAction SilentlyContinue).Count) { throw 'game processes of the user are running: not starting anything' }
if (Test-Path $gc) { throw "$gc exists already" }
robocopy $GameCopy $gc /E /NFL /NDL /NJH /NJS /NP | Out-Null
Copy-Item (Join-Path $build 'dbghelp.dll') (Join-Path $gc 'dbghelp.dll') -Force
$mod = Join-Path $gc 'mods\zar-multiplayer'; Copy-Item (Join-Path $build 'zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll') -Force; Set-Content (Join-Path $mod 'zar.ini') "role = off`r`n" -Encoding ascii
. "$PSScriptRoot\live-lib24.ps1"
$gc = Join-Path $root 'gc'; $gameLogs = Join-Path $gc 'logs'; $live = Join-Path $root 'logs\live-fake'; $null = New-Item -ItemType Directory -Force $live; Remove-Item (Join-Path $live '*') -Recurse -Force -ErrorAction SilentlyContinue
$pass = 0; $fail = 0; function Ok([bool]$c, [string]$m) { if ($c) { $script:pass++; Say "  PASS  $m" } else { $script:fail++; Say "  FAIL  $m" } }
$RPC = 29901; $CTL = 29902; $hub = $null
function Hub([string]$cmd) { $c = New-Object Net.Sockets.TcpClient; $c.Connect('127.0.0.1', $CTL); $s = $c.GetStream(); $w = New-Object IO.StreamWriter($s); $w.AutoFlush = $true; $r = New-Object IO.StreamReader($s); $w.WriteLine($cmd); $l = $r.ReadLine(); $c.Close(); return $l }
function Fk([int]$node) { return @{ ZAR_STEAM_FAKE = "${RPC}:$node"; ZAR_STEAM_NO_OVERLAY = '1' } }
function Ml([int]$id) { return ((Mod-Log $id) -join "`n") }
try {
    Say '--- fake-Steam live test (stage 24): real game windows, fake Steam hub, host + 2 guests through the tunnel ---'
    $hub = Start-Process -FilePath $hubExe -ArgumentList "$RPC $CTL 5" -PassThru -WindowStyle Hidden -RedirectStandardOutput (Join-Path $live 'hub.txt'); Start-Sleep -Seconds 1; Ok (-not $hub.HasExited) "hub started (pid $($hub.Id)), 5 ms one-way delay"
    $A = Boot (Fk 0) 8; $ssA = Tc $A 'steamstate'; Ok ($ssA -match 'steam avail=1') "host: Steam mode ready against the fake ($(($ssA -split "`n")[0]))"
    Ok ((Ml $A) -match 'STEAMNET: Steam mode READY with a FAKE STEAM') 'host log says: fake Steam, development switch'
    $rc = Tc $A 'hoststeam'; Ok ($rc -match 'rc=none') 'host: hoststeam accepted'; $s = Wait-State $A 'hosting-waiting' 30; Ok ($s['state'] -eq 'hosting-waiting') "host: hosting-waiting ($($s['state']))"
    $lis = @(Get-NetTCPConnection -OwningProcess $A -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }); Ok ($lis.Count -ge 1 -and @($lis | ? { $_ -notmatch '^127\.' }).Count -eq 0) "host: only loopback listeners: $($lis -join ' ')"
    # guest B accepts the invite
    $B = Boot (Fk 1) 6; $ssB = Tc $B 'steamstate'; Ok ($ssB -match 'steam avail=1') 'guest B: Steam mode ready'
    Say "      hub: $(Hub 'invite 0 1')"
    $sb = Wait-State $B 'joined' 40; Ok ($sb['state'] -eq 'joined') "guest B joined through Steam ($($sb['state']), index $($sb['my_index']))"
    $sa = Wait-State $A 'hosting' 20 2; Ok ($sa['players'] -eq '2') "host sees 2 players ($($sa['players']))"
    $lh = Ml $A; $direct = @($lh -split "`n" | ? { $_ -match 'FRONT: (control|data|guest 1).*from loopback' }).Count; Ok ($direct -eq 0) "host front door: NO connection came from 127.0.0.1 (every guest connection, the game's data connection included, came through the tunnel from 127.77.0.x): $direct direct"
    $lb = Ml $B; Ok ($lb -match 'STEAMNET invite accepted in Steam' -and $lb -match 'a mod lobby \("zmpl" = 21\)' -and $lb -match 'welcome received from' -and $lb -match 'API: Steam tunnel ready') 'guest B log: invite held, data checked, mod lobby, welcome, tunnel ready'
    $lis = @(Get-NetTCPConnection -OwningProcess $B -State Listen -ErrorAction SilentlyContinue | % { "$($_.LocalAddress):$($_.LocalPort)" }); Ok ($lis.Count -ge 1 -and @($lis | ? { $_ -notmatch '^127\.' }).Count -eq 0) "guest B: its tunnel listener is on 127.0.0.1 only: $($lis -join ' ')"
    $la = Ml $A; Ok ($la -match 'FRONT: control connection from 127\.77\.0\.10 accepted' -or $la -match 'FRONT: control connection from 127\.77\.0\.') 'host: the front door saw the guest from its own tunnel source address 127.77.0.x (not 127.0.0.1)'
    Ok ($la -match 'G1 relay: the host game accepted guest 1''s authenticated connection') 'host: the host GAME accepted guest 1 (the tunnel connection, handed over by the front door)'
    $gl = Game-Log $A; Say "      host game log: $($gl.Count) lines"; Ok (@($gl | ? { $_ -match 'joined|connected|guest|Hello' }).Count -gt 0 -and @($gl | ? { $_ -match 'Steam event' }).Count -eq 0) 'host game log: a normal guest session, and no Steam event at all'
    # guest C
    $C = Boot (Fk 2) 6; Say "      hub: $(Hub 'invite 0 2')"
    $sc = Wait-State $C 'joined' 40; Ok ($sc['state'] -eq 'joined') "guest C joined through Steam ($($sc['state']), index $($sc['my_index']))"
    $sa = Wait-State $A 'hosting' 20 3; Ok ($sa['players'] -eq '3') "host sees 3 players ($($sa['players']))"
    Ok ($sb['my_index'] -eq '1' -and $sc['my_index'] -eq '2') "indices: B = $($sb['my_index']) (guest 1), C = $($sc['my_index']) (extra guest)"
    Start-Sleep -Seconds 4
    $sa = St $A; Ok ($sa['_text'] -match 'roster 0' -and $sa['_text'] -match 'roster 2') 'host roster has all three players'
    $stB = Tc $B 'steamstate'; $stA = Tc $A 'steamstate'; Say "      host: $(($stA -split "`n")[0]) | $(($stA -split "`n")[1])"; Say "      guest B: $(($stB -split "`n")[1])"
    Ok ($stA -match 'peers=2' -and $stA -match 'streams=[4-9]') 'host: 2 tunnel peers, several streams open'
    Ok ((Ml $C) -match 'LAT table received' -or (Ml $B) -match 'LAT table received') 'a guest received the host''s latency table over the tunnel'
    foreach ($id in $A, $B, $C) { Ok ((Ml $id) -notmatch 'EXCEPTION|differs from the build|DISABLED') "instance ${id}: no EXCEPTION / disabled line" }
    # an extra guest leaves and comes back through a new invite
    $null = Tc $C 'leave'; $ic = Wait-State $C 'idle' 20; Ok ($ic['state'] -eq 'idle') 'guest C left'; $sa = Wait-State $A 'hosting' 20 2; Ok ($sa['players'] -eq '2') "host back to 2 players ($($sa['players']))"
    Ok ((Ml $C) -match 'STEAMNET left lobby#') 'guest C left the Steam lobby'
    Say "      hub: $(Hub 'invite 0 2')"; $sc = Wait-State $C 'joined' 40; Ok ($sc['state'] -eq 'joined') "guest C re-joined through a second invite ($($sc['state']), index $($sc['my_index']))"
    $sa = Wait-State $A 'hosting' 20 3; Ok ($sa['players'] -eq '3') 'host: 3 players again'
    # a PC vanishes (the hub kills node 2: lobby membership ends, session failed callbacks)
    Say "      hub: $(Hub 'kill 2')"; Start-Sleep -Seconds 3; $sa = Wait-State $A 'hosting' 20 2; Ok ($sa['players'] -eq '2') "host: the vanished guest is gone after the Steam loss ($($sa['players']) players)"
    Ok ((Ml $A) -match 'member left: ' -and (Ml $A) -match 'peer user#\d+ gone') 'host log: member left, peer gone'
    # the host stops hosting: guest B must notice
    $rc = Tc $A 'leave'; $ia = Wait-State $A 'idle' 20; Ok ($ia['state'] -in 'idle', 'failed') "host left ($($ia['state']))"
    $sb = Wait-State $B 'failed' 25; Ok ($sb['state'] -in 'failed', 'idle') "guest B noticed the host going away ($($sb['state']) $($sb['fail']))"
    foreach ($id in $A, $B) { $lis = @(Get-NetTCPConnection -OwningProcess $id -State Listen -ErrorAction SilentlyContinue); Ok ($lis.Count -eq 0) "instance ${id}: no listener left after the session" }
    Say "      hub: $(Hub 'stats')"
    foreach ($id in $A, $B, $C) { Ok ((Ml $id) -notmatch 'EXCEPTION') "instance ${id}: no EXCEPTION at the end" }
} finally {
    Stop-All; if ($hub -and -not $hub.HasExited) { Stop-Process -Id $hub.Id -Force }; Start-Sleep -Seconds 2
    Copy-Item (Join-Path $live '*') (Join-Path $root 'logs') -Force -ErrorAction SilentlyContinue
    if (-not $KeepCopy) { $left = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $_.Path -like "$gc*" }); if ($left.Count -eq 0) { Remove-Item $gc -Recurse -Force; Say 'throwaway copy deleted' } else { Say "NOT deleting $gc : processes still running" } }
}
Say "fake-Steam live test: $pass passed, $fail failed"; exit $(if ($fail) { 1 } else { 0 })