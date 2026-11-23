# make-package.ps1 (mod 22.0) - builds THE package (one zip) laid out exactly like the game folder, from the RELEASE build (no -Dev: no development switch is in the DLL):
#     <repo>\dist\zar-multiplayer-v22.0.zip   role = menu: the in-game MULTIPLAYER MOD panel (Ctrl+Shift+O)
#   Everything is written inside <repo>\dist (the folder is recreated); nothing is installed anywhere and no game folder is touched.
#   Top level of the zip:  dbghelp.dll (the loader), zar-multiplayer-READ-ME-FIRST.txt (short note), mods\zar-multiplayer\... (mod DLL, zar.ini, docs, Remove.cmd, version.txt, dist-manifest.txt, source).
# Reproducible: the DLLs are built twice (once from the repository sources, once from the SHIPPED src folder) and compared; zip entries are sorted, have fixed time stamps and forward-slash names.
# Also runs the privacy grep over everything that goes into the zip (ASCII + UTF-16, inside the DLLs too): the user's name, user-profile paths, repository folder name -> must be 0 hits.
param([string]$GameExe = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$stage = Split-Path $here -Parent
$root = $stage
. (Join-Path $stage 'src\_paths.ps1')      # $ToolsDir, $GameCopy, $DefaultCc (environment variables ZAR_TOOLS / ZAR_GAME_COPY, else <repo>\tools and <repo>\game-copy)
if ($GameExe -eq '') { $GameExe = Join-Path $GameCopy 'zombies-arent-real.exe' }
$cc = $DefaultCc
$src = Join-Path $stage 'src'
$dist = Join-Path $stage 'dist'
$tmp = Join-Path $dist '_build'
$tpl = Join-Path $here 'template'
$modver = '22.0'
$zipName = 'zar-multiplayer-v22.0.zip'
$ascii = New-Object Text.ASCIIEncoding

$exeHash = (Get-FileHash -LiteralPath $GameExe -Algorithm SHA256).Hash.ToUpperInvariant()
$builtFor = [regex]::Match((Get-Content -Raw (Join-Path $src 'mod\gameaddr.generated.h')), 'GA_EXE_SHA256 "([0-9A-F]{64})"').Groups[1].Value      # the game build the DLL is built for (generated header)
if ($exeHash -ne $builtFor) { throw "the game exe ($GameExe, SHA-256 $exeHash) is not the build src\mod\gameaddr.generated.h was made for ($builtFor): give the right exe with -GameExe" }
if (Test-Path -LiteralPath $dist) { Remove-Item -LiteralPath $dist -Recurse -Force }
$null = New-Item -ItemType Directory -Force $dist, $tmp

& (Join-Path $src 'build.ps1') -Cc $cc -Out (Join-Path $tmp 'a') | Out-Null
$loaderHash = (Get-FileHash (Join-Path $tmp 'a\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
$modHash = (Get-FileHash (Join-Path $tmp 'a\zar-multiplayer.dll') -Algorithm SHA256).Hash.ToUpperInvariant()

function Write-Text([string]$path, [string]$text) {      # CRLF, ASCII (no BOM)
    $t = ($text -replace "`r?`n", "`r`n")
    if ($t -match '[^\x00-\x7F]') { throw "non-ASCII character in $path" }
    $null = New-Item -ItemType Directory -Force (Split-Path $path -Parent)
    [IO.File]::WriteAllText($path, $t, $ascii)
}
function Fill([string]$t) { $t.Replace('@@EXE_SHA256@@', $exeHash).Replace('@@MODVER@@', $modver) }

function Build-Layout() {
    $lay = Join-Path $dist 'package'
    $mod = Join-Path $lay 'mods\zar-multiplayer'
    $null = New-Item -ItemType Directory -Force (Join-Path $mod 'src')
    Copy-Item (Join-Path $tmp 'a\dbghelp.dll') (Join-Path $lay 'dbghelp.dll')                  # top level: the loader, exactly where the game looks for it (no second copy anywhere)
    Copy-Item (Join-Path $tmp 'a\zar-multiplayer.dll') (Join-Path $mod 'zar-multiplayer.dll')
    Write-Text (Join-Path $mod 'zar.ini.example') ([IO.File]::ReadAllText((Join-Path $src 'zar.ini.example')))
    foreach ($d in 'loader', 'mod', 'minhook') { Copy-Item (Join-Path $src $d) (Join-Path $mod "src\$d") -Recurse }
    Copy-Item (Join-Path $src 'build.ps1') (Join-Path $mod 'src\build.ps1'); Copy-Item (Join-Path $mod 'zar.ini.example') (Join-Path $mod 'src\zar.ini.example')
    # text files from the template: placeholders filled, CRLF, ASCII
    foreach ($f in Get-ChildItem -LiteralPath $tpl -File) {
        $t = Fill ([IO.File]::ReadAllText($f.FullName))
        if ($f.Name -eq 'READ-ME-FIRST.txt') { Write-Text (Join-Path $lay 'zar-multiplayer-READ-ME-FIRST.txt') $t }
        else { Write-Text (Join-Path $mod $f.Name) $t }
    }
    $ver = "Zombies Aren't Real multiplayer mod`r`nmod-version=$modver`r`nexe-sha256=$exeHash`r`nloader-sha256=$loaderHash`r`nmod-sha256=$modHash`r`nminhook=1.3.4`r`n"
    [IO.File]::WriteAllText((Join-Path $mod 'version.txt'), $ver, $ascii)
    $eh = "Expected SHA-256 hashes (same as ..\version.txt)`r`nzombies-arent-real.exe (the game version this mod was built for): $exeHash`r`ndbghelp.dll (the loader, in the game folder): $loaderHash`r`nzar-multiplayer.dll: $modHash`r`n`r`nBuilt with llvm-mingw (clang x86_64-w64-mingw32, ucrt, -O2, static); build.ps1 in this folder rebuilds both DLLs.`r`n"
    [IO.File]::WriteAllText((Join-Path $mod 'src\EXPECTED-HASHES.txt'), $eh, $ascii)
    # zar.ini, ready to use
    $ini = "; zar.ini - settings of the multiplayer mod (read when the game starts). All options with their defaults: zar.ini.example. Edit with Notepad, save, start the game again.`r`nrole = menu`r`n; role = menu: the in-game panel. Start the game, click MULTIPLAYER MOD (top-left of the start menu) or press Ctrl+Shift+O.`r`n; role = off switches the whole mod off (an empty file named DISABLED in this folder does the same). steamlog = 0 stops the Steam log. steam = 0 switches the Steam mode off. overlay = 0 switches the panel off.`r`n"
    [IO.File]::WriteAllText((Join-Path $mod 'zar.ini'), $ini, $ascii)
    # the list of what the zip contains (everything except zar.ini and this list itself)
    $rels = Get-ChildItem -LiteralPath $mod -File -Recurse | ForEach-Object { $_.FullName.Substring($mod.Length + 1) } | Where-Object { @('zar.ini', 'dist-manifest.txt') -notcontains $_ } | Sort-Object { $_ } -CaseSensitive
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

# privacy grep: ASCII + UTF-16LE, case-insensitive, every file that goes into the zip (the DLLs included)
$latin = [Text.Encoding]::GetEncoding(28591)
$bad = @($env:USERNAME, $env:USERPROFILE, ($env:SystemDrive + '\Users'), 'zar-mod')      # the current user's name and profile path, taken from the environment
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

$lay = Build-Layout
$hits = Privacy-Grep $lay
if ($hits -ne 0) { throw "privacy grep found $hits hit(s)" }
$zip = Join-Path $dist $zipName
$files = Write-Zip $lay $zip
$top = $files | ForEach-Object { $_.Rel.Split('/')[0] } | Sort-Object -Unique

# check: rebuild from the shipped src folder, compare hashes
& (Join-Path $lay 'mods\zar-multiplayer\src\build.ps1') -Cc $cc -Out (Join-Path $tmp 'b') | Out-Null
$l2 = (Get-FileHash (Join-Path $tmp 'b\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant(); $m2 = (Get-FileHash (Join-Path $tmp 'b\zar-multiplayer.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
if ($l2 -ne $loaderHash -or $m2 -ne $modHash) { throw "rebuild from the shipped src differs ($l2 / $m2)" }
$o = Join-Path $lay 'mods\zar-multiplayer\src\out'; if (Test-Path $o) { Remove-Item $o -Recurse -Force }
Remove-Item -LiteralPath $tmp -Recurse -Force
$final = $zip      # the zip stays in <repo>\dist (no second copy in the repository root)

"mod version         : $modver"
"expected exe SHA-256: $exeHash"
"loader SHA-256      : $loaderHash"
"mod SHA-256         : $modHash"
"rebuild from the shipped src folder: identical hashes"
"zip                 : $final ($((Get-Item $final).Length) bytes, SHA-256 $((Get-FileHash $final -Algorithm SHA256).Hash)), $($files.Count) entries, privacy grep: 0 hits"
"top level           : $($top -join ', ')"