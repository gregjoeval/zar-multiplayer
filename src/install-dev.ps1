# Development only: builds the two DLLs (DEVELOPMENT build, -Dev) (llvm-mingw from %ZAR_TOOLS%, default <repo>\tools) and installs the v21 layout into the game COPY: game-copy\dbghelp.dll (loader) and
# game-copy\mods\zar-multiplayer\ (zar-multiplayer.dll, zar.ini = role off if absent, zar.ini.example). Never touches the real Steam install. Refuses while a game process runs from the copy.
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\_paths.ps1"; $root = $RepoRoot
$copy = $GameCopy; $out = $DevBuildDir      # the DEVELOPMENT build (-Dev): the dev switches the run-*.ps1 helpers set exist only there
if (-not $NoBuild) { & "$PSScriptRoot\build.ps1" -Cc $DefaultCc -Dev -Out $out }
$running = @(Get-Process zombies-arent-real -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$copy*" })
if ($running.Count) { throw "game process(es) $($running.Id -join ',') run from the copy: not replacing files (close them yourself)" }
$mod = Join-Path $copy 'mods\zar-multiplayer'
$null = New-Item -ItemType Directory -Force $mod
Copy-Item "$out\dbghelp.dll" "$copy\dbghelp.dll" -Force   # v20 and later: no spare copy under mods\zar-multiplayer\loader any more
Copy-Item "$out\zar-multiplayer.dll" "$mod\zar-multiplayer.dll" -Force; Copy-Item "$PSScriptRoot\zar.ini.example" "$mod\zar.ini.example" -Force
if (-not (Test-Path "$mod\zar.ini")) { Set-Content "$mod\zar.ini" "role = off`r`n" -Encoding ascii }
Get-ChildItem $copy\dbghelp.dll, $mod -Recurse -File | Select-Object FullName, Length | Format-Table -AutoSize
