# make-package.ps1 - builds stage8\dist\zar-coop-mod\ and stage8\dist\zar-coop-mod.zip from the stage 8 DLL sources.
# Reproducible: path-stripped, timestamp-free DLL build; fixed zip timestamps and entry order; relative paths only.
# Reads (never writes): stage8\dll sources, the game exe (for its SHA-256 only). Writes only under stage8\dist.
param([string]$GameExe = '')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$stage = Split-Path $here -Parent
$root = Split-Path $stage -Parent
if ($GameExe -eq '') { $GameExe = Join-Path $root 'game-copy\zombies-arent-real.exe' }
$dist = Join-Path $stage 'dist'
$out = Join-Path $dist 'zar-coop-mod'
$zip = Join-Path $dist 'zar-coop-mod.zip'
$tmp = Join-Path $dist '_build'
$tpl = Join-Path $here 'template'

$exeHash = (Get-FileHash -LiteralPath $GameExe -Algorithm SHA256).Hash.ToUpperInvariant()
foreach ($d in @($out, $tmp)) { if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force } }
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
$null = New-Item -ItemType Directory -Force $out, $tmp

& (Join-Path $here 'build-dll.ps1') -OutFile (Join-Path $tmp 'dbghelp.dll')
Copy-Item (Join-Path $tmp 'dbghelp.dll') (Join-Path $out 'dbghelp.dll')
$dllHash = (Get-FileHash (Join-Path $out 'dbghelp.dll') -Algorithm SHA256).Hash

# text files: placeholders filled, CRLF line endings, ASCII, no BOM
$ascii = New-Object Text.ASCIIEncoding
foreach ($f in Get-ChildItem -LiteralPath $tpl -File) {
    $t = [IO.File]::ReadAllText($f.FullName).Replace('@@EXE_SHA256@@', $exeHash)
    $t = ($t -replace "`r?`n", "`r`n")
    if ($t -match '[^\x00-\x7F]') { throw "non-ASCII character in $($f.Name)" }
    [IO.File]::WriteAllText((Join-Path $out $f.Name), $t, $ascii)
}
Copy-Item (Join-Path $stage 'dll\zar.ini.example') (Join-Path $out 'zar.ini.example')
[IO.File]::WriteAllText((Join-Path $out 'steam_appid.txt'), '5185890', $ascii)   # exactly the 7 bytes the game copy needs
[IO.File]::WriteAllText((Join-Path $out 'version.txt'), "Zombies Aren't Real co-op mod, stage 8 build`r`nexpected game exe SHA-256: $exeHash`r`ndbghelp.dll SHA-256: $dllHash`r`n", $ascii)

# zip: fixed timestamps, sorted entries, forward-slash names, a top-level folder zar-coop-mod/
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$fs = [IO.File]::Open($zip, 'Create')
$za = New-Object IO.Compression.ZipArchive($fs, [IO.Compression.ZipArchiveMode]::Create)
$stamp = New-Object DateTimeOffset (2026, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
foreach ($f in (Get-ChildItem -LiteralPath $out -File | Sort-Object Name)) {
    $e = $za.CreateEntry('zar-coop-mod/' + $f.Name, [IO.Compression.CompressionLevel]::Optimal)
    $e.LastWriteTime = $stamp
    $s = $e.Open(); $b = [IO.File]::ReadAllBytes($f.FullName); $s.Write($b, 0, $b.Length); $s.Dispose()
}
$za.Dispose(); $fs.Dispose()
Remove-Item -LiteralPath $tmp -Recurse -Force

"expected exe SHA-256: $exeHash"
"dbghelp.dll SHA-256 : $dllHash"
Get-ChildItem -LiteralPath $out | Select-Object Name, Length | Format-Table -AutoSize
"zip: $zip  ($((Get-Item $zip).Length) bytes, SHA-256 $((Get-FileHash $zip -Algorithm SHA256).Hash))"
