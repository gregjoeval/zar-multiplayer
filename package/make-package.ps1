# make-package.ps1 - builds stage11\dist\zar-coop\ (the folder that is unzipped into the game folder as mods\zar-coop\) and stage11\dist\zar-coop.zip (top level: mods\zar-coop\...).
# Reproducible: path-free, timestamp-free DLL builds (src\build.ps1), fixed zip timestamps and entry order. Reads (never writes): stage11\src, the game exe (SHA-256 only).
# Writes only under stage11\dist. As a check it rebuilds both DLLs from the SHIPPED src folder and compares hashes.
param([string]$GameExe = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$stage = Split-Path $here -Parent
$root = Split-Path $stage -Parent
if ($GameExe -eq '') { $GameExe = Join-Path $root 'game-copy\zombies-arent-real.exe' }
$cc = Join-Path $root 'tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe'
$src = Join-Path $stage 'src'
$dist = Join-Path $stage 'dist'
$out = Join-Path $dist 'zar-coop'
$zip = Join-Path $dist 'zar-coop.zip'
$tmp = Join-Path $dist '_build'
$tpl = Join-Path $here 'template'
$modver = '11.0'
$ascii = New-Object Text.ASCIIEncoding

$exeHash = (Get-FileHash -LiteralPath $GameExe -Algorithm SHA256).Hash.ToUpperInvariant()
foreach ($d in @($out, $tmp)) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
$null = New-Item -ItemType Directory -Force $out, $tmp

& (Join-Path $src 'build.ps1') -Cc $cc -Out (Join-Path $tmp 'a')
$loaderHash = (Get-FileHash (Join-Path $tmp 'a\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
$modHash = (Get-FileHash (Join-Path $tmp 'a\zar-coop.dll') -Algorithm SHA256).Hash.ToUpperInvariant()

# layout
$null = New-Item -ItemType Directory -Force (Join-Path $out 'loader'), (Join-Path $out 'src')
Copy-Item (Join-Path $tmp 'a\dbghelp.dll') (Join-Path $out 'loader\dbghelp.dll')
Copy-Item (Join-Path $tmp 'a\zar-coop.dll') (Join-Path $out 'zar-coop.dll')
Copy-Item (Join-Path $src 'zar.ini.example') (Join-Path $out 'zar.ini.example')
# source: full source + build script (no tests: they need a captured log; no dev scripts: they refer to the developer's game copy)
foreach ($d in 'loader', 'mod', 'minhook') { Copy-Item (Join-Path $src $d) (Join-Path $out "src\$d") -Recurse }
Copy-Item (Join-Path $src 'build.ps1') (Join-Path $out 'src\build.ps1'); Copy-Item (Join-Path $src 'zar.ini.example') (Join-Path $out 'src\zar.ini.example')

# text files: placeholders filled, CRLF line endings, ASCII, no BOM
foreach ($f in Get-ChildItem -LiteralPath $tpl -File) {
    $t = [IO.File]::ReadAllText($f.FullName).Replace('@@EXE_SHA256@@', $exeHash).Replace('@@MODVER@@', $modver)
    $t = ($t -replace "`r?`n", "`r`n")
    if ($t -match '[^\x00-\x7F]') { throw "non-ASCII character in $($f.Name)" }
    [IO.File]::WriteAllText((Join-Path $out $f.Name), $t, $ascii)
}
$ver = "Zombies Aren't Real co-op mod`r`nmod-version=$modver`r`nexe-sha256=$exeHash`r`nloader-sha256=$loaderHash`r`nmod-sha256=$modHash`r`nminhook=1.3.4`r`n"
[IO.File]::WriteAllText((Join-Path $out 'version.txt'), $ver, $ascii)
$eh = "Expected SHA-256 hashes (same as ..\version.txt)`r`nzombies-arent-real.exe (the game version this mod was built for): $exeHash`r`nloader\dbghelp.dll: $loaderHash`r`nzar-coop.dll: $modHash`r`n`r`nBuilt with llvm-mingw (clang x86_64-w64-mingw32, ucrt, -O2, static); build.ps1 in this folder rebuilds both DLLs.`r`n"
[IO.File]::WriteAllText((Join-Path $out 'src\EXPECTED-HASHES.txt'), $eh, $ascii)

# check: rebuild from the shipped src folder, compare
& (Join-Path $out 'src\build.ps1') -Cc $cc -Out (Join-Path $tmp 'b') | Out-Null
$l2 = (Get-FileHash (Join-Path $tmp 'b\dbghelp.dll') -Algorithm SHA256).Hash.ToUpperInvariant(); $m2 = (Get-FileHash (Join-Path $tmp 'b\zar-coop.dll') -Algorithm SHA256).Hash.ToUpperInvariant()
if ($l2 -ne $loaderHash -or $m2 -ne $modHash) { throw "rebuild from the shipped src differs ($l2 / $m2)" }
"rebuild from the shipped src folder: identical hashes"
if (Test-Path (Join-Path $out 'src\out')) { Remove-Item (Join-Path $out 'src\out') -Recurse -Force }

# zip: fixed timestamps, sorted entries, forward-slash names, top level mods/zar-coop/
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$fs = [IO.File]::Open($zip, 'Create')
$za = New-Object IO.Compression.ZipArchive($fs, [IO.Compression.ZipArchiveMode]::Create)
$stamp = New-Object DateTimeOffset (2026, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
$files = Get-ChildItem -LiteralPath $out -File -Recurse | ForEach-Object { [pscustomobject]@{ Rel = $_.FullName.Substring($out.Length + 1).Replace('\', '/'); Path = $_.FullName } } | Sort-Object { $_.Rel } -CaseSensitive
foreach ($f in $files) {
    $e = $za.CreateEntry('mods/zar-coop/' + $f.Rel, [IO.Compression.CompressionLevel]::Optimal)
    $e.LastWriteTime = $stamp
    $s = $e.Open(); $b = [IO.File]::ReadAllBytes($f.Path); $s.Write($b, 0, $b.Length); $s.Dispose()
}
$za.Dispose(); $fs.Dispose()
Remove-Item -LiteralPath $tmp -Recurse -Force

"expected exe SHA-256: $exeHash"
"loader SHA-256      : $loaderHash"
"mod SHA-256         : $modHash"
$tot = ($files | ForEach-Object { (Get-Item $_.Path).Length } | Measure-Object -Sum).Sum
"files: $($files.Count), unpacked $tot bytes"
"zip: $zip  ($((Get-Item $zip).Length) bytes, SHA-256 $((Get-FileHash $zip -Algorithm SHA256).Hash))"
