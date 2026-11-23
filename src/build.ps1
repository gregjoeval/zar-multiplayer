# build.ps1 - builds the two DLLs of the multiplayer mod from the sources in this folder. Relative paths only; nothing is installed anywhere.
#   -Out    output folder (default: <repo>\out\build, or <repo>\out\build-dev with -Dev)  ->  <Out>\dbghelp.dll (the loader) and <Out>\zar-multiplayer.dll (the mod)
#   -Cc     the C compiler: llvm-mingw's x86_64-w64-mingw32-clang (default: that name on PATH; or set ZAR_CC to a full path)
#   -Dev    DEVELOPMENT build: adds -DZAR_DEV. The development switches (ZAR_STEAM_FAKE, the ZAR_TEST_CONTROL debug pipe, ZAR_FORCE_*, ZAR_LAT_DEBUG_DELAY, *_SELFTEST, ZAR_NO_PERSIST, ZAR_PANEL_PORT, ...) exist ONLY in this build;
#           the live tests run against it. Without -Dev (the release build, what players get) none of them is compiled in: no lookup, no code, no name in the binary. The loader is identical in both.
# The resource compiler (llvm-windres, same folder as the compiler) is found next to -Cc, or on PATH.
# The build embeds no build paths (compiled from this folder with relative names, -ffile-prefix-map) and no timestamps, so the same sources + compiler give identical files.
param([string]$Out = '', [string]$Cc = $env:ZAR_CC, [switch]$Dev)
$ErrorActionPreference = 'Stop'
if ($Cc -eq '') { $Cc = 'x86_64-w64-mingw32-clang' }
if ($Out -eq '') { $Out = Join-Path (Split-Path $PSScriptRoot -Parent) $(if ($Dev) { 'out\build-dev' } else { 'out\build' }) }
$null = New-Item -ItemType Directory -Force $Out
$Out = (Resolve-Path $Out).Path
if (Test-Path -LiteralPath $Cc) { $env:PATH = (Split-Path (Resolve-Path $Cc).Path -Parent) + ';' + $env:PATH }
Push-Location $PSScriptRoot
try {
    $obj = Join-Path $Out '_obj'; $null = New-Item -ItemType Directory -Force $obj
    $cc = if (Test-Path -LiteralPath $Cc) { (Resolve-Path $Cc).Path } else { $Cc }
    $rc = 'x86_64-w64-mingw32-windres'
    & $rc -O coff -i 'loader\loader.rc' -o "$obj\loader.res.o"; if ($LASTEXITCODE -ne 0) { throw 'loader resource build failed' }
    & $rc -O coff -i 'mod\mod.rc' -o "$obj\mod.res.o"; if ($LASTEXITCODE -ne 0) { throw 'mod resource build failed' }
    $common = @('-O2', '-ffile-prefix-map=.=src', '-Wl,--no-insert-timestamp', '-Wl,--build-id=none')
    # the loader: no C runtime at all (tiny; its whole source is loader\loader.c)
    & $cc @common -s -shared -nostdlib -ffreestanding -fno-builtin '-Wl,-e,DllMain' -o "$Out\dbghelp.dll" 'loader\loader.c' "$obj\loader.res.o" -lkernel32
    if ($LASTEXITCODE -ne 0) { throw 'loader build failed' }
    # the mod
    $mh = 'minhook'
    [string[]]$defs = @(); if ($Dev) { $defs = @('-DZAR_DEV') }
    & $cc @common @defs -static -shared -o "$Out\zar-multiplayer.dll" 'mod\zarhook.c' "$mh\src\buffer.c" "$mh\src\hook.c" "$mh\src\trampoline.c" "$mh\src\hde\hde64.c" "$obj\mod.res.o" `
        "-I$mh\include" -Imod -lws2_32 -liphlpapi -ladvapi32 -lgdi32 -luuid -lwinmm -fms-extensions -Wno-incompatible-pointer-types-discards-qualifiers
    if ($LASTEXITCODE -ne 0) { throw 'zar-multiplayer.dll build failed' }
    Remove-Item -Recurse -Force $obj
} finally { Pop-Location }
Get-Item "$Out\dbghelp.dll", "$Out\zar-multiplayer.dll" | Select-Object Name, Length | Format-Table -AutoSize
"build: $(if ($Dev) { 'DEVELOPMENT (-DZAR_DEV)' } else { 'RELEASE' }) -> $Out"
