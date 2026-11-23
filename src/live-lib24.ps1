# live-lib24.ps1 (stage 24, mod 21.1, development only) - helpers for loop-back live tests of the run-time API with the game COPY (never the Steam install).
# Instances start in role = menu with NO arguments (env ZAR_ROLE=menu for that process only) and are driven only through the debug pipe (ZAR_TEST_CONTROL=1).
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot
$gc = Join-Path $root 'gc'; $exe = Join-Path $gc 'zombies-arent-real.exe'; $gc18 = Join-Path $root 'gc18'      # gc = v21 throwaway copy, gc18 = a second throwaway copy that holds the v18 mod (from stage20\dist\base)
$live = Join-Path $root 'logs\live'; $null = New-Item -ItemType Directory -Force $live
$gameLogs = Join-Path $gc 'logs'; $gameLogs18 = Join-Path $gc18 'logs'
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class ZW19 { [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint f);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int cx, int cy, uint f);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int l, t, r, b; } }
'@
$script:mine = New-Object Collections.Generic.List[int]; $script:started = @{}
function Say([string]$m) { Write-Host $m; Add-Content -Path (Join-Path $live 'live-results.txt') -Value $m }
function Start-Zar([hashtable]$env2 = @{}, [switch]$V18, [string]$GameArgs = '') {
    $g = if ($V18) { $gc18 } else { $gc }; $ex = Join-Path $g 'zombies-arent-real.exe'
    $pre = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | % { $_.Id })
    # the panel hosts on 28015 (ZAR_PANEL_PORT, dev only), the one port of every test instance is 28015, so the tests run next to a session on the default port 27015 (loop-back only)
    $base = @{ ZAR_ROLE = 'menu'; ZAR_TEST_CONTROL = '1'; ZAR_NO_PERSIST = '1'; ZAR_LOG_DIR = $live; ZAR_PANEL_PORT = '28015'; ZAR_GAME_PORT = '28015' }
    if ($V18) { $base['ZAR_DATA_PORT'] = '28016'; $base['ZAR_CTL_PORT'] = '28017' }       # the v18 mod still has three ports
    foreach ($k in $env2.Keys) { $base[$k] = $env2[$k] }
    $names = @('ZAR_STEAMLOG','ZAR_STEAM','ZAR_STEAM_FAKE','ZAR_STEAM_NO_OVERLAY','ZAR_STEAM_LOBBY','ZAR_ROLE','ZAR_LINK','ZAR_SOLO_FALLBACK','ZAR_NO_MERGE','ZAR_FORCE_PROTO','ZAR_TEST_CONTROL','ZAR_NO_PERSIST','ZAR_LOG_DIR','ZAR_LABEL','ZAR_KEY','ZAR_HOST','ZAR_GAME_PORT','ZAR_DATA_PORT','ZAR_CTL_PORT','ZAR_BIND','ZAR_FORCE_VERSION_FAIL','ZAR_DEBUG','ZAR_OVERLAY','ZAR_MENU_KEY','ZAR_FORCE_OVERLAY_FAIL','ZAR_PANEL_PORT','ZAR_HOST_ADDRESS')
    $old = @{}; foreach ($n in $names) { $old[$n] = [Environment]::GetEnvironmentVariable($n, 'Process'); [Environment]::SetEnvironmentVariable($n, $null, 'Process') }
    try { foreach ($k in $base.Keys) { [Environment]::SetEnvironmentVariable($k, [string]$base[$k], 'Process') }; if ($GameArgs) { $p = Start-Process -FilePath $ex -WorkingDirectory $g -ArgumentList $GameArgs -PassThru } else { $p = Start-Process -FilePath $ex -WorkingDirectory $g -PassThru } }
    finally { foreach ($n in $names) { [Environment]::SetEnvironmentVariable($n, $old[$n], 'Process') } }
    Start-Sleep -Milliseconds 800
    $new = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | ? { $pre -notcontains $_.Id })
    foreach ($q in $new) { if ($q.Path -notlike "$g*") { throw "PID $($q.Id) not from the throwaway copy: $($q.Path)" } }
    $script:mine.Add($p.Id); $script:started[$p.Id] = $p.StartTime.ToUniversalTime()
    Say "  started PID $($p.Id) (from the throwaway copy $(Split-Path $g -Leaf)) env: $((($base.GetEnumerator() | ? { $_.Key -notin 'ZAR_LOG_DIR' } | % { "$($_.Key)=$($_.Value)" }) -join ' '))"
    return $p.Id
}
function Stop-Mine([int]$id) { if ($script:mine.Contains($id)) { $p = Get-Process -Id $id -ErrorAction SilentlyContinue; if ($p -and ($p.Path -like "$gc*" -or $p.Path -like "$gc18*")) { Stop-Process -Id $id -Force; $null = $p.WaitForExit(8000) }; $null = $script:mine.Remove($id) } }
function Stop-All { foreach ($i in @($script:mine)) { Stop-Mine $i } }
function Title([int]$id) { $p = Get-Process -Id $id -ErrorAction SilentlyContinue; if (-not $p) { return '<gone>' }; return $p.MainWindowTitle }
function Wait-Window([int]$id, [int]$sec = 60) { $t0 = Get-Date; while (((Get-Date) - $t0).TotalSeconds -lt $sec) { if (Title $id) { return $true }; Start-Sleep -Milliseconds 500 }; return $false }
function Press-Enter([int]$id) {
    if (-not $script:mine.Contains($id)) { throw "PID $id is not mine" }
    $p = Get-Process -Id $id -ErrorAction Stop; if ($p.Path -notlike "$gc*" -and $p.Path -notlike "$gc18*") { throw 'not a throwaway copy' }
    [void][ZW19]::PostMessageW($p.MainWindowHandle, 0x100, [IntPtr]0x0D, [IntPtr]0x001C0001); Start-Sleep -Milliseconds 80; [void][ZW19]::PostMessageW($p.MainWindowHandle, 0x101, [IntPtr]0x0D, [IntPtr]0xC01C0001)
}
function Boot([hashtable]$env2 = @{}, [int]$wait = 8, [switch]$V18, [string]$GameArgs = '') { $id = Start-Zar $env2 -V18:$V18 -GameArgs $GameArgs; if (-not (Wait-Window $id 90)) { throw "no window for $id" }; Start-Sleep -Seconds 4; Press-Enter $id; Start-Sleep -Seconds $wait; return $id }
function Tc([int]$id, [string]$cmd, [int]$timeoutMs = 5000) {
    $c = New-Object System.IO.Pipes.NamedPipeClientStream('.', "zar-multiplayer-test-$id", [System.IO.Pipes.PipeDirection]::InOut)
    try { $c.Connect($timeoutMs); $w = New-Object System.IO.StreamWriter($c); $w.AutoFlush = $true; $r = New-Object System.IO.StreamReader($c); $w.WriteLine($cmd)
          $out = @(); while ($true) { $l = $r.ReadLine(); if ($null -eq $l -or $l -eq 'END') { break }; $out += $l }; return ($out -join "`n") } finally { $c.Dispose() }
}
function St([int]$id) { $t = Tc $id 'state'; $h = @{}; foreach ($kv in ($t -split "`n")[0] -split ' ') { $a = $kv -split '=', 2; if ($a.Count -eq 2) { $h[$a[0]] = $a[1] } }; $h['_text'] = $t; return $h }
function Wait-State([int]$id, [string]$state, [int]$sec = 20, [int]$players = -1) {
    $t0 = Get-Date; $s = $null
    while (((Get-Date) - $t0).TotalSeconds -lt $sec) { $s = St $id; if ($s['state'] -eq $state -and ($players -lt 0 -or [int]$s['players'] -eq $players)) { return $s }; Start-Sleep -Milliseconds 150 }
    return $s
}
function Mod-Log([int]$id) { $f = Join-Path $live "zar-multiplayer-$id.log"; if (Test-Path $f) { return @(Get-Content $f -ErrorAction SilentlyContinue) } return @() }
function Save-GameLogs { $d = Join-Path $live 'gamelogs'; $null = New-Item -ItemType Directory -Force $d; foreach ($f in @(Get-ChildItem $gameLogs -File -Filter 'coop-*.txt' -ErrorAction SilentlyContinue)) { try { Copy-Item $f.FullName (Join-Path $d $f.Name) -Force } catch {} } }
function Game-Log([int]$id) {
    Save-GameLogs; $d = Join-Path $live 'gamelogs'; $t0 = $script:started[$id]; $best = $null; $bd = 1e9
    foreach ($f in @(Get-ChildItem $d -File -Filter 'coop-*.txt' -ErrorAction SilentlyContinue)) { if ($f.Name -match '^coop-(\d{8})-(\d{6})\.txt$') { $ft = [datetime]::ParseExact($Matches[1] + $Matches[2], 'yyyyMMddHHmmss', $null); $dd = ($ft - $t0).TotalSeconds; if ($dd -ge -2 -and $dd -le 40 -and $dd -lt $bd) { $bd = $dd; $best = $f } } }
    if ($best) { return @(Get-Content $best.FullName -ErrorAction SilentlyContinue) } return @()
}
function Sockets([int]$id) { @(Get-NetTCPConnection -OwningProcess $id -ErrorAction SilentlyContinue) }


# ---------------------------------------------------------------- stage 19: driving and looking at the mod's own panel (posted window messages to windows THIS script started; pictures)
Add-Type -AssemblyName System.Drawing
[void][ZW19]::SetProcessDPIAware()     # the game is DPI aware: pictures and client coordinates must be physical pixels
function Hwnd([int]$id) { if (-not $script:mine.Contains($id)) { throw "PID $id is not mine" }; $p = Get-Process -Id $id -ErrorAction Stop; if ($p.Path -notlike "$gc*" -and $p.Path -notlike "$gc18*") { throw 'not a throwaway copy' }; return $p.MainWindowHandle }
function Client([int]$id) { $r = New-Object ZW19+RECT; [void][ZW19]::GetClientRect((Hwnd $id), [ref]$r); return @{ w = $r.r; h = $r.b } }
function Ovl([int]$id) {     # parsed "ovl" debug output: state fields, widget rects, last event
    $t = Tc $id 'ovl'; $h = @{ text = $t; w = @{} }
    foreach ($l in $t -split "`n") {
        if ($l -match '^ovl w id=(\d+) kind=(\d+) rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+) en=(\d)') { $h.w[[int]$Matches[1]] = @{ x = [int]$Matches[3]; y = [int]$Matches[4]; w = [int]$Matches[5]; h = [int]$Matches[6]; en = [int]$Matches[7] } }
        elseif ($l -match '^ovl state=') { foreach ($kv in $l.Substring(4) -split ' ') { $a = $kv -split '=', 2; if ($a.Count -eq 2) { $h[$a[0]] = $a[1] } } }
        elseif ($l -match '^ovl fields ') { foreach ($kv in $l.Substring(11) -split ' ') { $a = $kv -split '=', 2; if ($a.Count -eq 2) { $h["f_" + $a[0]] = $a[1] } } }
        elseif ($l -match '^ovl cost ') { $h.cost = $l }
        elseif ($l -match '^ovl lastev ') { $h.lastev = $l }
        elseif ($l -match '^ovl why=(.*)') { $h.why = $Matches[1] }
        elseif ($l -match '^ovl haddr=(.*)') { $h.haddr = $Matches[1] }
    }
    return $h
}
function Wait-Ovl([int]$id, [scriptblock]$cond, [int]$sec = 10) { $t0 = Get-Date; $o = $null; while (((Get-Date) - $t0).TotalSeconds -lt $sec) { $o = Ovl $id; if (& $cond $o) { return $o }; Start-Sleep -Milliseconds 150 }; return $o }
function Post-Mouse([int]$id, [string]$what, [int]$x, [int]$y) {     # client coordinates
    $h = Hwnd $id; $l = [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF))
    switch ($what) { 'move' { [void][ZW19]::PostMessageW($h, 0x200, [IntPtr]0, $l) } 'down' { [void][ZW19]::PostMessageW($h, 0x201, [IntPtr]1, $l) } 'up' { [void][ZW19]::PostMessageW($h, 0x202, [IntPtr]0, $l) } 'rdown' { [void][ZW19]::PostMessageW($h, 0x204, [IntPtr]2, $l) } 'rup' { [void][ZW19]::PostMessageW($h, 0x205, [IntPtr]0, $l) } }
}
function Click-Xy([int]$id, [int]$x, [int]$y) { Post-Mouse $id move $x $y; Start-Sleep -Milliseconds 60; Post-Mouse $id down $x $y; Start-Sleep -Milliseconds 80; Post-Mouse $id up $x $y; Start-Sleep -Milliseconds 150 }
function Click-W([int]$id, [int]$wid) {      # click the centre of a panel widget (rect from the overlay's own report; fb pixels == client pixels is checked by the caller)
    $o = Ovl $id; $w = $o.w[$wid]; if (-not $w) { throw "widget $wid not on screen of PID $id" }; Click-Xy $id ([int]($w.x + $w.w / 2)) ([int]($w.y + $w.h / 2))
}
function Post-Key([int]$id, [int]$vk, [int]$scan) { $h = Hwnd $id; [void][ZW19]::PostMessageW($h, 0x100, [IntPtr]$vk, [IntPtr](1 -bor ($scan -shl 16))); Start-Sleep -Milliseconds 60; [void][ZW19]::PostMessageW($h, 0x101, [IntPtr]$vk, [IntPtr](1 -bor ($scan -shl 16) -bor 0xC0000000)); Start-Sleep -Milliseconds 120 }
function Post-Text([int]$id, [string]$s) { $h = Hwnd $id; foreach ($ch in $s.ToCharArray()) { [void][ZW19]::PostMessageW($h, 0x102, [IntPtr][int]$ch, [IntPtr]1); Start-Sleep -Milliseconds 25 }; Start-Sleep -Milliseconds 120 }
$VK = @{ F9 = @(0x78, 0x43); TAB = @(0x09, 0x0F); ESC = @(0x1B, 0x01); ENTER = @(0x0D, 0x1C); BACK = @(0x08, 0x0E); END = @(0x23, 0x4F); HOME = @(0x24, 0x47); LEFT = @(0x25, 0x4B); DELETE = @(0x2E, 0x53) }
function Key([int]$id, [string]$k) { Post-Key $id $VK[$k][0] $VK[$k][1] }
function Shot([int]$id, [string]$name) {     # a picture of the game window (PrintWindow) -> live\<name>.png; plus the overlay's own back-buffer dump <name>-bb.bmp when the debug pipe knows it
    $h = Hwnd $id; $rc = New-Object ZW19+RECT; [void][ZW19]::GetClientRect($h, [ref]$rc)
    $bmp = New-Object System.Drawing.Bitmap $rc.r, $rc.b; $g = [System.Drawing.Graphics]::FromImage($bmp); $hdc = $g.GetHdc(); [void][ZW19]::PrintWindow($h, $hdc, 2); $g.ReleaseHdc($hdc); $g.Dispose()
    $bmp.Save((Join-Path $live "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
}
function Shot-Bb([int]$id, [string]$name) { $r = Tc $id "ovl shot $name"; $f = Join-Path $live "$name.bmp"; if (Test-Path $f) { $b = [System.Drawing.Bitmap]::FromFile($f); $b.Save((Join-Path $live "$name.png"), [System.Drawing.Imaging.ImageFormat]::Png); $b.Dispose(); Remove-Item $f }; return $r }
function Private-Bytes([int]$id) { $p = Get-Process -Id $id -ErrorAction SilentlyContinue; if ($p) { return @{ priv = $p.PrivateMemorySize64; handles = $p.HandleCount; threads = $p.Threads.Count } } return $null }

