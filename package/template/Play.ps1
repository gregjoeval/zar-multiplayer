# Play.ps1 - starts YOUR COPY of the game (made by Install.ps1) with the right co-op arguments from its zar.ini.
# It sets no global (system or user) environment settings and changes nothing outside the game copy folder.
# Dry run (prints the command, starts nothing):  Play.ps1 -DryRun     Other copy:  Play.ps1 -Game <folder>
[CmdletBinding()]
param(
    [string]$Game = '',
    [Alias('WhatIf')][switch]$DryRun,
    [int]$CheckSeconds = 8
)
$ErrorActionPreference = 'Stop'
$pkg = $PSScriptRoot
$exeName = 'zombies-arent-real.exe'

function Fail([string]$msg) { Write-Host ''; Write-Host $msg -ForegroundColor Red; Write-Host ''; exit 1 }

if ($Game -eq '') {
    $rec = Join-Path $pkg 'installed.txt'
    if (Test-Path -LiteralPath $rec) { $Game = (Get-Content -LiteralPath $rec -TotalCount 1).Trim() }
    if ($Game -eq '') { $Game = Join-Path $pkg 'game' }
}
$Game = ([IO.Path]::GetFullPath($Game)).TrimEnd('\')
$exe = Join-Path $Game $exeName
if (-not (Test-Path -LiteralPath $exe)) { Fail "Your installed copy was not found at '$Game'. Run Install.cmd first (or pass -Game <folder>)." }
foreach ($f in 'dbghelp.dll', 'steam_appid.txt', 'zar.ini') {
    if (-not (Test-Path -LiteralPath (Join-Path $Game $f))) { Fail "'$f' is missing in '$Game'. Run Install.cmd again." }
}

# read zar.ini (same rules as the mod: key = value, ; or # starts a comment)
$cfg = @{}
foreach ($line in (Get-Content -LiteralPath (Join-Path $Game 'zar.ini'))) {
    $t = $line.Trim()
    if ($t -eq '' -or $t.StartsWith(';') -or $t.StartsWith('#') -or $t.StartsWith('[')) { continue }
    $i = $t.IndexOf('=')
    if ($i -lt 1) { continue }
    $v = $t.Substring($i + 1).Trim()
    if ($v.Length -ge 2 -and $v.StartsWith('"') -and $v.EndsWith('"')) { $v = $v.Substring(1, $v.Length - 2) }
    $cfg[$t.Substring(0, $i).Trim().ToLowerInvariant()] = $v
}
function Port([string]$name, [int]$def) { $n = 0; if ($cfg.ContainsKey($name) -and [int]::TryParse($cfg[$name], [ref]$n) -and $n -ge 1 -and $n -le 65535) { return $n } else { return $def } }
$gamePort = Port 'game_port' 27015
$dataPort = Port 'data_port' 27016
$role = if ($cfg.ContainsKey('role')) { $cfg['role'].ToLowerInvariant() } else { 'passive' }

if ($role -eq 'host') {
    $gameArgs = @('--coop-host', "$gamePort")
    $what = 'HOST'
    $bind = if ($cfg.ContainsKey('bind')) { $cfg['bind'] } else { '127.0.0.1' }
    $note = if ($bind -eq '127.0.0.1') { 'Listening on this PC only (nobody else can join).' } else { "Listening on $bind - friends on other PCs can join (needs ports $gamePort, $dataPort and $(Port 'control_port' 27017) reachable)." }
    if ($bind -ne '127.0.0.1' -and -not $cfg.ContainsKey('key')) { $note += ' WARNING: no key is set, anyone who can reach you can join.' }
} elseif ($role -eq 'guest') {
    if (-not $cfg.ContainsKey('host') -or $cfg['host'] -eq '') { Fail "zar.ini has no 'host =' line. Run Install.cmd again or add the host's address." }
    $first = ($cfg.ContainsKey('first_guest') -and $cfg['first_guest'] -eq '1')
    $port = if ($first) { $gamePort } else { $dataPort }
    $gameArgs = @('--coop-join', "$($cfg['host']):$port")
    $what = if ($first) { 'GUEST (first to join: game port)' } else { 'GUEST (later guest: data port)' }
    $note = "Joining $($cfg['host']) on port $port."
} else {
    Fail "zar.ini says role = $role. Expected host or guest. Run Install.cmd again."
}
$cmdLine = '"' + $exe + '" ' + ($gameArgs -join ' ')

Write-Host ''
Write-Host "Role   : $what"
Write-Host "Command: $cmdLine"
Write-Host "Folder : $Game"
Write-Host $note
Write-Host 'Logs   : zar-logs next to dbghelp.dll (in the folder above)'
if ($DryRun) { Write-Host ''; Write-Host 'DRY RUN: nothing was started.' -ForegroundColor Yellow; exit 0 }

$running = @(Get-Process -Name 'zombies-arent-real' -ErrorAction SilentlyContinue | Where-Object { $_.Path -and ($_.Path -ieq $exe) })
if ($running.Count -gt 0) { Fail "The game copy is already running (PID $($running[0].Id)). Close it first." }

$t0 = Get-Date
$p = Start-Process -FilePath $exe -ArgumentList $gameArgs -WorkingDirectory $Game -PassThru
Write-Host ''
Write-Host "Started the game copy, PID $($p.Id). Checking in $CheckSeconds seconds ..."
Start-Sleep -Seconds $CheckSeconds

$procs = @(Get-Process -Name 'zombies-arent-real' -ErrorAction SilentlyContinue | Where-Object { $_.StartTime -ge $t0.AddSeconds(-2) })
$ok = $false; $bounced = $false
foreach ($q in $procs) {
    $path = $null; try { $path = $q.Path } catch { }
    if ($path -and ($path -ieq $exe)) { $ok = $true; Write-Host "OK: PID $($q.Id) is running from your copy." -ForegroundColor Green }
    elseif ($path -and $path -match '(?i)\\steamapps\\') { $bounced = $true; Write-Host "PID $($q.Id) is running from the Steam install, not your copy:" -ForegroundColor Red; Write-Host "  $path" }
    elseif ($path) { Write-Host "PID $($q.Id) runs from: $path" }
}
if ($bounced) {
    Write-Host ''
    Write-Host 'The copy handed over to Steam, which started the ORIGINAL game (no co-op mod). Close that window.' -ForegroundColor Red
    Write-Host "Usual cause: steam_appid.txt is missing or wrong in your copy folder. It must exist next to the exe and contain 5185890."
    Write-Host 'Fix: run Install.cmd again (it restores the file), then Play.cmd. Make sure Steam itself is running and you own the game.'
} elseif (-not $ok) {
    Write-Host ''
    Write-Host 'No game process from your copy was found. It may have closed or failed to start; see zar-logs and the game''s own logs folder.' -ForegroundColor Yellow
}
Write-Host ''
