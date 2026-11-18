# make-package.ps1 (stage 19, mod 17.0) - builds the ready-made zips laid out exactly like the game folder:
#     dist\zar-coop-base.zip      role = menu           (the in-game CO-OP MOD panel; "Host a session.cmd" still makes the guest zip from it)
#     dist\zar-coop-observe.zip   role = steam-observe  (the two-player Steam capture)
#   Top level of every zip:  dbghelp.dll (the loader), zar-coop-READ-ME-FIRST.txt (short note), mods\zar-coop\... (mod DLL, zar.ini, docs, source, helper .cmd files).
# Reproducible: the DLLs are built twice (and once more from the SHIPPED src folder) and compared; zip entries are sorted, have fixed time stamps and forward-slash names.
# Also runs the privacy grep over everything that goes into the zips (ASCII + UTF-16, inside the DLLs too): the user's name, user-profile paths, repository folder name -> must be 0 hits.
param([string]$GameExe = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$stage = Split-Path $here -Parent
$root = Split-Path $stage -Parent
if ($GameExe -eq '') { $GameExe = Join-Path $root 'game-copy\zombies-arent-real.exe' }
$cc = Join-Path $root 'tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe'
$src = Join-Path $stage 'src'
$dist = Join-Path $stage 'dist'
$tmp = Join-Path $dist '_build'
$tpl = Join-Path $here 'template'
$modver = '17.0'
$ascii = New-Object Text.ASCIIEncoding

$exeHash = (Get-FileHash -LiteralPath $GameExe -Algorithm SHA256).Hash.ToUpperInvariant()
if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
$null = New-Item -ItemType Directory -Force $dist, $tmp
foreach ($n in 'base', 'observe') { $d = Join-Path $dist $n; if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force }; $z = Join-Path $dist "zar-coop-$n.zip"; if (Test-Path -LiteralPath $z) { Remove-Item -LiteralPath $z -Force } }

& (Join-Path $src 'build.ps1') -Cc $cc -Out (Join-Path $tmp 'a') | Out-Null
$loaderHash = (Get-FileHash (Join-Path $tmp 'a\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
$modHash = (Get-FileHash (Join-Path $tmp 'a\zar-coop.dll') -Algorithm SHA256).Hash.ToUpperInvariant()

function Write-Text([string]$path, [string]$text) {      # CRLF, ASCII (no BOM)
    $t = ($text -replace "`r?`n", "`r`n")
    if ($t -match '[^\x00-\x7F]') { throw "non-ASCII character in $path" }
    $null = New-Item -ItemType Directory -Force (Split-Path $path -Parent)
    [IO.File]::WriteAllText($path, $t, $ascii)
}
function Fill([string]$t) { $t.Replace('@@EXE_SHA256@@', $exeHash).Replace('@@MODVER@@', $modver) }

function Build-Layout([string]$name, [string]$role) {
    $lay = Join-Path $dist $name
    $mod = Join-Path $lay 'mods\zar-coop'
    $null = New-Item -ItemType Directory -Force (Join-Path $mod 'loader'), (Join-Path $mod 'src'), (Join-Path $mod 'dist-files')
    Copy-Item (Join-Path $tmp 'a\dbghelp.dll') (Join-Path $lay 'dbghelp.dll')                  # top level: the loader, exactly where the game looks for it
    Copy-Item (Join-Path $tmp 'a\dbghelp.dll') (Join-Path $mod 'loader\dbghelp.dll')           # spare copy (Setup.cmd, Host a session.cmd)
    Copy-Item (Join-Path $tmp 'a\zar-coop.dll') (Join-Path $mod 'zar-coop.dll')
    Write-Text (Join-Path $mod 'zar.ini.example') ([IO.File]::ReadAllText((Join-Path $src 'zar.ini.example')))
    foreach ($d in 'loader', 'mod', 'minhook') { Copy-Item (Join-Path $src $d) (Join-Path $mod "src\$d") -Recurse }
    Copy-Item (Join-Path $src 'build.ps1') (Join-Path $mod 'src\build.ps1'); Copy-Item (Join-Path $mod 'zar.ini.example') (Join-Path $mod 'src\zar.ini.example')
    # text files from the template: placeholders filled, CRLF, ASCII
    foreach ($f in Get-ChildItem -LiteralPath $tpl -File) {
        $t = Fill ([IO.File]::ReadAllText($f.FullName))
        if ($f.Name -eq 'READ-ME-FIRST-base.txt') { Write-Text (Join-Path $lay 'zar-coop-READ-ME-FIRST.txt') $t }
        elseif ($f.Name -eq 'guest-READ-ME-FIRST.txt') { Write-Text (Join-Path $mod 'dist-files\guest-READ-ME-FIRST.txt') $t }
        else { Write-Text (Join-Path $mod $f.Name) $t }
    }
    $ver = "Zombies Aren't Real co-op mod`r`nmod-version=$modver`r`nexe-sha256=$exeHash`r`nloader-sha256=$loaderHash`r`nmod-sha256=$modHash`r`nminhook=1.3.4`r`n"
    [IO.File]::WriteAllText((Join-Path $mod 'version.txt'), $ver, $ascii)
    $eh = "Expected SHA-256 hashes (same as ..\version.txt)`r`nzombies-arent-real.exe (the game version this mod was built for): $exeHash`r`nloader\dbghelp.dll (= the top-level dbghelp.dll): $loaderHash`r`nzar-coop.dll: $modHash`r`n`r`nBuilt with llvm-mingw (clang x86_64-w64-mingw32, ucrt, -O2, static); build.ps1 in this folder rebuilds both DLLs.`r`n"
    [IO.File]::WriteAllText((Join-Path $mod 'src\EXPECTED-HASHES.txt'), $eh, $ascii)
    # zar.ini, ready to use
    $ini = "; zar.ini - settings of the co-op mod (this file is read when the game starts). All options with their defaults: zar.ini.example. Edit with Notepad, save, start the game again.`r`nrole = $role`r`n"
    if ($role -eq 'menu') { $ini += "; role = menu: the in-game panel. Start the game, click CO-OP MOD (top-left of the start menu / globe) or press the hotkey (menu_key, default Ctrl+Shift+O). overlay = 0 switches the panel off; role = off switches the whole mod off.`r`n; Optional: menu_key = ctrl+shift+o   overlay = 1`r`n" }
    elseif ($role -eq 'off') { $ini += "; role = off: the mod does nothing; the game behaves exactly as without it. To host: double-click `"Host a session.cmd`" in this folder.`r`n" }
    else { $ini += "; role = steam-observe: the game runs as normal; the mod only writes a log of what the game and Steam do (README.txt, HELPING TEST). Back to normal: role = off.`r`n" }
    [IO.File]::WriteAllText((Join-Path $mod 'zar.ini'), $ini, $ascii)
    # the manifest of what "Host a session.cmd" copies into a guest zip: the shipped files only (no zar.ini, no host tools, no host checklist, no manifest, no dist-files)
    $skip = @('zar.ini', 'Host a session.cmd', 'Stop hosting.cmd', 'HOST-CHECKLIST.txt', 'dist-manifest.txt')
    $rels = Get-ChildItem -LiteralPath $mod -File -Recurse | ForEach-Object { $_.FullName.Substring($mod.Length + 1) } | Where-Object { $skip -notcontains $_ -and -not $_.StartsWith('dist-files\') } | Sort-Object { $_ } -CaseSensitive
    Write-Text (Join-Path $mod 'dist-manifest.txt') (($rels -join "`n") + "`n")
    return $lay
}

function Write-Zip([string]$lay, [string]$zip) {
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $fs = [IO.File]::Open($zip, 'Create')
    $za = New-Object IO.Compression.ZipArchive($fs, [IO.Compression.ZipArchiveMode]::Create)
    $stamp = New-Object DateTimeOffset (2026, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
    $files = Get-ChildItem -LiteralPath $lay -File -Recurse | ForEach-Object { [pscustomobject]@{ Rel = $_.FullName.Substring($lay.Length + 1).Replace('\', '/'); Path = $_.FullName } } | Sort-Object { $_.Rel } -CaseSensitive
    foreach ($f in $files) {
        $e = $za.CreateEntry($f.Rel, [IO.Compression.CompressionLevel]::Optimal)
        $e.LastWriteTime = $stamp
        $s = $e.Open(); $b = [IO.File]::ReadAllBytes($f.Path); $s.Write($b, 0, $b.Length); $s.Dispose()
    }
    $za.Dispose(); $fs.Dispose()
    return $files
}

# privacy grep: ASCII + UTF-16LE, case-insensitive, every file that goes into a zip (the DLLs included)
$latin = [Text.Encoding]::GetEncoding(28591)
$bad = @($env:USERNAME, ($env:SystemDrive + '\Users'), 'zar-mod', '<display-name>')
function Privacy-Grep([string]$lay) {
    $hits = 0
    foreach ($f in Get-ChildItem -LiteralPath $lay -File -Recurse) {
        $s = $latin.GetString([IO.File]::ReadAllBytes($f.FullName))
        foreach ($p in $bad) {
            $u16 = ($p.ToCharArray() | ForEach-Object { [string]$_ + [char]0 }) -join ''
            foreach ($pat in @($p, $u16)) { if ($s.IndexOf($pat, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $hits++; "PRIVACY HIT: '$p' in $($f.FullName)" } }
        }
    }
    return $hits
}

$summary = @()
foreach ($v in @(@('base', 'menu'), @('observe', 'steam-observe'))) {
    $lay = Build-Layout $v[0] $v[1]
    $hits = Privacy-Grep $lay
    if ($hits -ne 0) { throw "privacy grep found $hits hit(s) in $($v[0])" }
    $zip = Join-Path $dist "zar-coop-$($v[0]).zip"
    $files = Write-Zip $lay $zip
    $summary += "$($v[0]): $zip  ($((Get-Item $zip).Length) bytes, SHA-256 $((Get-FileHash $zip -Algorithm SHA256).Hash)), $($files.Count) entries, privacy grep: 0 hits"
    $top = $files | ForEach-Object { $_.Rel.Split('/')[0] } | Sort-Object -Unique
    $summary += "   top level: $($top -join ', ')"
}

# check: rebuild from the shipped src folder (inside the base layout), compare hashes
& (Join-Path $dist 'base\mods\zar-coop\src\build.ps1') -Cc $cc -Out (Join-Path $tmp 'b') | Out-Null
$l2 = (Get-FileHash (Join-Path $tmp 'b\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant(); $m2 = (Get-FileHash (Join-Path $tmp 'b\zar-coop.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
if ($l2 -ne $loaderHash -or $m2 -ne $modHash) { throw "rebuild from the shipped src differs ($l2 / $m2)" }
foreach ($n in 'base', 'observe') { $o = Join-Path $dist "$n\mods\zar-coop\src\out"; if (Test-Path $o) { Remove-Item $o -Recurse -Force } }
Remove-Item -LiteralPath $tmp -Recurse -Force

"mod version         : $modver"
"expected exe SHA-256: $exeHash"
"loader SHA-256      : $loaderHash"
"mod SHA-256         : $modHash"
"rebuild from the shipped src folder: identical hashes"
$summary
