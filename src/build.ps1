# Stage 8: builds the proxy dbghelp.dll and copies it into game-copy (the copy only; never the Steam install).
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$root = Split-Path (Split-Path $here -Parent) -Parent
$bin  = Join-Path $root 'tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin'
$mh   = Join-Path $root 'tools\minhook\minhook-1.3.4'
$cc   = Join-Path $bin 'x86_64-w64-mingw32-clang.exe'
$out  = "$here\dbghelp.dll"
& $cc -O2 -static -shared -DPROXY_DBGHELP -o $out "$here\zarhook.c" `
    "$mh\src\buffer.c" "$mh\src\hook.c" "$mh\src\trampoline.c" "$mh\src\hde\hde64.c" `
    -I"$mh\include" -I"$here" -lws2_32 -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers
if ($LASTEXITCODE -ne 0) { throw 'dbghelp.dll proxy build failed' }
if ($env:ZAR_NO_INSTALL -eq '1') { 'built only (ZAR_NO_INSTALL=1): not copied to game-copy' } else { Copy-Item $out (Join-Path $root 'game-copy\dbghelp.dll') -Force }
Get-Item $out | Format-Table Name,Length

