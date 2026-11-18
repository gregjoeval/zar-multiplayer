# Install.ps1 - makes your own private copy of the game next to this package, adds the co-op files and writes zar.ini.
# It only READS from your Steam install. It never writes anything under Steam or Program Files.
#
# Interactive:      double-click Install.cmd
# Non-interactive:  Install.ps1 -Source <game folder> -Destination <new folder> -Role host|guest [-AllowOtherPCs] [-HostAddress <addr> -Key <key> [-FirstGuest]]
# Dry run:          add -WhatIf (checks everything, copies and writes nothing)
[CmdletBinding()]
param(
    [string]$Source = '',
    [string]$Destination = '',
    [ValidateSet('', 'host', 'guest')][string]$Role = '',
    [string]$HostAddress = '',
    [string]$Key = '',
    [switch]$FirstGuest,
    [switch]$AllowOtherPCs,
    [string]$ExpectedHash = '@@EXE_SHA256@@',
    [Alias('DryRun')][switch]$WhatIf
)
$ErrorActionPreference = 'Stop'
$pkg = $PSScriptRoot
$interactive = ($Role -eq '')
$exeName = 'zombies-arent-real.exe'
$appId = '5185890'

function Fail([string]$msg, [int]$code = 1) {
    Write-Host ''
    Write-Host 'INSTALL STOPPED' -ForegroundColor Red
    Write-Host $msg -ForegroundColor Red
    Write-Host ''
    exit $code
}
function Full([string]$p) { return ([IO.Path]::GetFullPath($p)).TrimEnd('\') }
function IsUnder([string]$path, [string]$parent) {
    if (-not $parent) { return $false }
    $a = (Full $path).ToLowerInvariant(); $b = (Full $parent).ToLowerInvariant()
    return ($a -eq $b) -or $a.StartsWith($b + '\')
}
function Ask([string]$q, [string]$default = '') {
    if ($default) { $r = Read-Host "$q [$default]" } else { $r = Read-Host $q }
    if ([string]::IsNullOrWhiteSpace($r)) { return $default }
    return $r.Trim().Trim('"')
}
function AskYesNo([string]$q, [bool]$default) {
    $d = if ($default) { 'Y/n' } else { 'y/N' }
    while ($true) {
        $r = (Read-Host "$q [$d]").Trim().ToLowerInvariant()
        if ($r -eq '') { return $default }
        if ($r -eq 'y' -or $r -eq 'yes') { return $true }
        if ($r -eq 'n' -or $r -eq 'no') { return $false }
    }
}

# ---------- Steam discovery (read only) ----------
function Get-SteamRoots {
    $roots = @()
    foreach ($k in @('HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
        try {
            $p = Get-ItemProperty -Path $k -ErrorAction Stop
            foreach ($n in 'SteamPath', 'InstallPath') { if ($p.$n) { $roots += (Full ([string]$p.$n)) } }
        } catch { }
    }
    $pf = ${env:ProgramFiles(x86)}
    if ($pf) { $roots += (Join-Path $pf 'Steam') }
    $seen = @{}; $out = @()
    foreach ($r in $roots) { if ($r -and -not $seen.ContainsKey($r.ToLowerInvariant()) -and (Test-Path -LiteralPath $r)) { $seen[$r.ToLowerInvariant()] = 1; $out += $r } }
    return $out
}
function Get-SteamLibraries([string[]]$roots) {
    $libs = @()
    foreach ($r in $roots) {
        $libs += $r
        $vdf = Join-Path $r 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($line in (Get-Content -LiteralPath $vdf -ErrorAction SilentlyContinue)) {
                if ($line -match '^\s*"(?:path|\d+)"\s+"([A-Za-z]:\\\\[^"]*)"\s*$') { $libs += ($Matches[1] -replace '\\\\', '\') }
            }
        }
    }
    $seen = @{}; $out = @()
    foreach ($l in $libs) { if ($l -and -not $seen.ContainsKey($l.ToLowerInvariant())) { $seen[$l.ToLowerInvariant()] = 1; $out += $l } }
    return $out
}
function Find-GameFolders([string[]]$libs) {
    $found = @()
    foreach ($l in $libs) {
        $common = Join-Path $l 'steamapps\common'
        $mf = Join-Path $l "steamapps\appmanifest_$appId.acf"
        if (Test-Path -LiteralPath $mf) {
            foreach ($line in (Get-Content -LiteralPath $mf -ErrorAction SilentlyContinue)) {
                if ($line -match '^\s*"installdir"\s+"([^"]+)"') {
                    $d = Join-Path $common $Matches[1]
                    if (Test-Path -LiteralPath (Join-Path $d $exeName)) { $found += $d }
                }
            }
        }
        if (Test-Path -LiteralPath $common) {
            foreach ($d in (Get-ChildItem -LiteralPath $common -Directory -ErrorAction SilentlyContinue)) {
                if (Test-Path -LiteralPath (Join-Path $d.FullName $exeName)) { $found += $d.FullName }
            }
        }
    }
    $seen = @{}; $out = @()
    foreach ($f in $found) { if (-not $seen.ContainsKey($f.ToLowerInvariant())) { $seen[$f.ToLowerInvariant()] = 1; $out += $f } }
    return $out
}

$steamRoots = @(Get-SteamRoots)
$steamLibs = @(Get-SteamLibraries $steamRoots)

Write-Host ''
Write-Host '=== Zombies Aren''t Real co-op mod: installer ===' -ForegroundColor Cyan
Write-Host 'Unofficial fan experiment. Use at your own risk. You need your own copy of the game.'
if ($WhatIf) { Write-Host '(DRY RUN: nothing will be copied or written)' -ForegroundColor Yellow }
Write-Host ''

# ---------- 1. find the game ----------
if ($Source -eq '') {
    $cands = @(Find-GameFolders $steamLibs)
    if ($cands.Count -ge 1) {
        Write-Host 'Found your game in Steam:'
        foreach ($c in $cands) { Write-Host "  $c" }
        if ($interactive) {
            if (AskYesNo "Use '$($cands[0])'?" $true) { $Source = $cands[0] }
        } else { $Source = $cands[0] }
    } else { Write-Host 'Could not find the game in your Steam libraries.' }
    if ($Source -eq '') {
        if (-not $interactive) { Fail 'Game folder not found. Pass -Source <folder that contains zombies-arent-real.exe>.' }
        Write-Host 'In Steam: right-click the game > Manage > Browse local files, then copy the folder path from the address bar.'
        $Source = Ask 'Path of the game folder (contains zombies-arent-real.exe)'
    }
}
$Source = Full $Source
$srcExe = Join-Path $Source $exeName
if (-not (Test-Path -LiteralPath $srcExe)) { Fail "'$srcExe' does not exist. Choose the game folder that contains $exeName." }

# ---------- 2. version check ----------
Write-Host "Checking the game version (SHA-256 of $exeName) ..."
$srcHash = (Get-FileHash -LiteralPath $srcExe -Algorithm SHA256).Hash.ToUpperInvariant()
if ($srcHash -ne $ExpectedHash.ToUpperInvariant()) {
    Fail ("Your game version differs from the one this mod was built for.`r`n" +
          "  your game : $srcHash`r`n  expected  : $($ExpectedHash.ToUpperInvariant())`r`n" +
          "Everyone playing together needs the same game update, and the mod must be rebuilt for a new version.`r`n" +
          "Make sure Steam has updated the game, and ask whoever gave you this package for a matching one.") 2
}
Write-Host 'Game version matches. OK.' -ForegroundColor Green

# ---------- 3. destination ----------
if ($Destination -eq '') {
    $def = Join-Path $pkg 'game'
    $Destination = if ($interactive) { Ask 'Where should your separate game copy go? (needs about 600 MB free)' $def } else { $def }
}
$Destination = Full $Destination
$marker = Join-Path $Destination 'zar-coop-installed.txt'
$forbidden = @($env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:windir) + $steamRoots + $steamLibs
foreach ($f in $forbidden) {
    if ($f -and (IsUnder $Destination $f)) { Fail "The destination '$Destination' is inside '$f' (Steam, Program Files or Windows). The copy must live somewhere else, for example a folder on your Desktop or Documents. Nothing was changed." 3 }
}
if ($Destination -match '(?i)\\steamapps(\\|$)') { Fail "The destination '$Destination' is inside a Steam library. Choose another folder. Nothing was changed." 3 }
$probe = $Destination
while ($probe) {
    if (Test-Path -LiteralPath (Join-Path $probe 'steamapps')) { Fail "The destination '$Destination' is inside a Steam library ('$probe'). Choose another folder. Nothing was changed." 3 }
    $parent = Split-Path $probe -Parent
    if ($parent -eq $probe) { break }
    $probe = $parent
}
if ((IsUnder $Destination $Source) -or (IsUnder $Source $Destination)) { Fail 'The destination and the game folder must not contain each other.' 3 }
if ($Destination.Length -le 3) { Fail 'Choose a folder, not a whole drive.' 3 }
if ((Test-Path -LiteralPath $Destination) -and -not (Test-Path -LiteralPath $marker)) {
    $existing = @(Get-ChildItem -LiteralPath $Destination -Force -ErrorAction SilentlyContinue)
    if ($existing.Count -gt 0) { Fail "The destination '$Destination' already exists and is not an earlier install of this mod. Choose an empty or new folder." 3 }
}
try {
    $drive = New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($Destination))
    if ($drive.IsReady -and $drive.AvailableFreeSpace -lt 700MB -and -not (Test-Path -LiteralPath $marker)) { Fail "Not enough free space on $($drive.Name) (need about 700 MB)." 3 }
} catch { }

# ---------- 4. role and settings ----------
if ($interactive) {
    Write-Host ''
    $r = ''
    while ($r -ne 'host' -and $r -ne 'guest') {
        $a = (Read-Host 'Will you HOST the game (H) or JOIN a friend (J)?').Trim().ToLowerInvariant()
        if ($a -eq 'h' -or $a -eq 'host') { $r = 'host' } elseif ($a -eq 'j' -or $a -eq 'join' -or $a -eq 'guest') { $r = 'guest' }
    }
    $Role = $r
    if ($Role -eq 'host') {
        $AllowOtherPCs = [bool](AskYesNo 'Will friends join from OTHER computers? (No = test on this PC only)' $true)
    } else {
        $HostAddress = Ask 'The host''s address (IP address or name, WITHOUT a port number)'
        $Key = Ask 'The key the host gave you (leave empty if none)'
        $FirstGuest = [switch](AskYesNo 'Are you the FIRST friend to join? (first uses the game port, everyone after uses the data port; the host will tell you)' $true)
    }
}
function NewKey {
    $alpha = 'abcdefghjkmnpqrstuvwxyz23456789'
    $rng = New-Object Security.Cryptography.RNGCryptoServiceProvider
    $sb = New-Object Text.StringBuilder
    $buf = New-Object byte[] 1
    while ($sb.Length -lt 19) {
        if ((($sb.Length + 1) % 5) -eq 0) { [void]$sb.Append('-'); continue }
        $rng.GetBytes($buf)
        if ($buf[0] -lt 248) { [void]$sb.Append($alpha[$buf[0] % 31]) }
    }
    return $sb.ToString()
}
if ($Key -ne '' -and $Key -notmatch '^[\x21-\x7E]{1,64}$') { Fail 'The key may only contain visible characters without spaces (1 to 64 characters).' }
if ($Key -match '"') { Fail 'The key must not contain a double quote character.' }

$ini = New-Object Collections.Generic.List[string]
$ini.Add('; zar.ini - written by Install.ps1. Edit with Notepad if you must; all players must use the same ports and the same pool3/plan3 values.')
$ini.Add('; The mod DLL reads this file when the game starts. Lines starting with ; are comments.')
if ($Role -eq 'host') {
    if ($AllowOtherPCs -and $Key -eq '') { $Key = NewKey }
    $ini.Add('role = host')
    if ($AllowOtherPCs) { $ini.Add('bind = 0.0.0.0'); $ini.Add('; 0.0.0.0 = friends on other PCs can connect (the Windows firewall and your router still have the final say).') }
    else { $ini.Add('bind = 127.0.0.1'); $ini.Add('; 127.0.0.1 = this PC only. For friends on other PCs set bind = 0.0.0.0 and set a key.') }
    if ($Key -ne '') { $ini.Add("key = $Key") }
} else {
    if ($HostAddress -eq '') { Fail 'A guest needs the host''s address (-HostAddress).' }
    if ($HostAddress -match ':') { Fail 'Give the host''s address WITHOUT a port number (ports are set automatically).' }
    if ($HostAddress -notmatch '^[A-Za-z0-9][A-Za-z0-9.-]*$') { Fail 'The host address may only contain letters, digits, dots and hyphens (for example 203.0.113.7 or myhost.example.com).' }
    $ini.Add('role = guest')
    $ini.Add("host = $HostAddress")
    if ($Key -ne '') { $ini.Add("key = $Key") }
    $ini.Add('; first_guest is read by Play.ps1 only: 1 = join the game port, 0 = join the data port. Ask the host which one you are.')
    $ini.Add("first_guest = $(if ($FirstGuest) { 1 } else { 0 })")
}
$ini.Add('game_port = 27015')
$ini.Add('data_port = 27016')
$ini.Add('control_port = 27017')
$ini.Add('pool3 = 1')
$ini.Add('pool3_strict = 1')
$ini.Add('plan3 = 1')
$ini.Add('barfix = 1')
$iniText = ($ini -join "`r`n") + "`r`n"

# ---------- 5. do it ----------
Write-Host ''
Write-Host 'Plan:'
Write-Host "  game (read only) : $Source"
Write-Host "  your copy        : $Destination"
Write-Host "  role             : $Role$(if ($Role -eq 'host') { if ($AllowOtherPCs) { ' (other PCs may connect)' } else { ' (this PC only)' } } else { " (joining $HostAddress, $(if ($FirstGuest) { 'first guest' } else { 'later guest' }))" })"
Write-Host '  zar.ini:'
foreach ($l in $ini) { if ($l -notmatch '^\s*;' ) { Write-Host "    $l" } }
Write-Host ''
if ($WhatIf) {
    Write-Host 'DRY RUN finished: nothing was copied or written.' -ForegroundColor Yellow
    exit 0
}

foreach ($f in 'dbghelp.dll', 'steam_appid.txt') { if (-not (Test-Path -LiteralPath (Join-Path $pkg $f))) { Fail "The package file '$f' is missing next to Install.ps1. Extract the whole zip first." } }
$null = New-Item -ItemType Directory -Force -Path $Destination
Write-Host 'Copying the game (this can take a minute) ...'
# top-level folders that belong to the original install's own runtime: never copied. dbghelp.dll, zar.ini and steam_appid.txt are replaced by ours.
$xd = @('logs', 'zar-logs', 'debug_dumps') | ForEach-Object { Join-Path $Source $_ }
$rargs = @($Source, $Destination, '/E', '/R:1', '/W:1', '/NFL', '/NDL', '/NJH', '/NJS', '/NP', '/XF', 'dbghelp.dll', 'zar.ini', 'steam_appid.txt', 'zar-coop-installed.txt', '/XD') + $xd
& robocopy.exe @rargs | Out-Null
if ($LASTEXITCODE -ge 8) { Fail "Copying failed (robocopy code $LASTEXITCODE). Is there enough disk space and is the game closed?" }
Copy-Item -LiteralPath (Join-Path $pkg 'dbghelp.dll') -Destination (Join-Path $Destination 'dbghelp.dll') -Force
Copy-Item -LiteralPath (Join-Path $pkg 'steam_appid.txt') -Destination (Join-Path $Destination 'steam_appid.txt') -Force
[IO.File]::WriteAllText((Join-Path $Destination 'zar.ini'), $iniText, (New-Object Text.ASCIIEncoding))
$dstHash = (Get-FileHash -LiteralPath (Join-Path $Destination $exeName) -Algorithm SHA256).Hash.ToUpperInvariant()
if ($dstHash -ne $srcHash) { Fail 'The copied game file does not match the original. Try again.' }
[IO.File]::WriteAllText($marker, "Separate game copy made by the co-op mod installer. Deleting this whole folder removes everything. The real game in Steam is untouched.`r`n")
[IO.File]::WriteAllText((Join-Path $pkg 'installed.txt'), $Destination + "`r`n")

Write-Host ''
Write-Host 'DONE. Your separate copy is ready:' -ForegroundColor Green
Write-Host "  $Destination"
Write-Host ''
if ($Role -eq 'host') {
    Write-Host 'Next: double-click Play.cmd to start hosting.'
    if ($AllowOtherPCs) {
        Write-Host ''
        Write-Host 'Tell your friends (a chat message is fine):' -ForegroundColor Cyan
        Write-Host '  - your address (see README.txt, "How to host")'
        Write-Host "  - the key: $Key"
        Write-Host '  - who joins first (the first friend says so during install; everyone after is a "later guest")'
        Write-Host 'And open TCP ports 27015, 27016 and 27017 (router / firewall): see README.txt, "Network".'
    }
} else {
    Write-Host 'Next: when the host says go, double-click Play.cmd.'
}
Write-Host ''
exit 0
