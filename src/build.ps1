# Stage 4A: builds the proxy dbghelp.dll and copies it into game-copy (the copy only; never the Steam install).
# zarlaunch.c is kept on disk but intentionally not built (Defender flagged the injector).
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$bin  = 'tools\llvm-mingw\llvm-mingw-20261104-ucrt-x86_64\bin'
$mh   = 'tools\minhook\minhook-1.3.4'
$cc   = Join-Path $bin 'x86_64-w64-mingw32-clang.exe'
$out  = "$here\dbghelp.dll"
& $cc -O2 -static -shared -DPROXY_DBGHELP -o $out "$here\zarhook.c" `
    "$mh\src\buffer.c" "$mh\src\hook.c" "$mh\src\trampoline.c" "$mh\src\hde\hde64.c" `
    -I"$mh\include" -I"$here" -lws2_32 -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers
if ($LASTEXITCODE -ne 0) { throw 'dbghelp.dll proxy build failed' }
Copy-Item $out 'game-copy\dbghelp.dll' -Force
Get-Item $out | Format-Table Name,Length


