@echo off
rem Remove.cmd - removes the multiplayer mod's loader from the game folder: deletes <game folder>\dbghelp.dll ONLY if it is this mod's loader, and the note <game folder>\zar-multiplayer-READ-ME-FIRST.txt
rem (if it is there). No other file is touched. Afterwards delete the folder mods\zar-multiplayer yourself.
rem
rem Paths: delayed expansion is OFF in the first part, where the folder names are taken from the script's own path and from FOR variables (with it ON, an exclamation mark in a folder name would be eaten).
rem Every path is used in double quotes, so ampersand, caret, parentheses, percent sign and spaces in the folder names do not matter.
rem Delayed expansion is switched ON only afterwards, for the messages and tests (an expanded value is never parsed again).
setlocal DisableDelayedExpansion
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("%MOD%\..\..") do set "GAME=%%~fI"
for %%I in ("%GAME%\mods\zar-multiplayer") do set "EXPECT=%%~fI"
set "EXE=%GAME%\zombies-arent-real.exe"
set "DST=%GAME%\dbghelp.dll"
set "KNOWN="
set "H="
if exist "%MOD%\version.txt" for /f "usebackq tokens=1,* delims==" %%a in ("%MOD%\version.txt") do if /i "%%a"=="loader-sha256" call set "KNOWN=%%KNOWN%% %%b"
if exist "%DST%" for /f "skip=1 delims=" %%h in ('certutil -hashfile "%DST%" SHA256 2^>nul ^| findstr /v /c:"CertUtil"') do if not defined H set "H=%%h"
if defined H set "H=%H: =%"
setlocal EnableDelayedExpansion
echo.
echo === Zombies Aren't Real multiplayer mod: Remove ===
echo.
if /i not "!MOD!"=="!EXPECT!" goto wrongplace
if not exist "!EXE!" goto wrongplace
if not defined KNOWN (
  echo version.txt with the loader hash is missing: cannot tell which dbghelp.dll is ours, so nothing is removed.
  goto fail
)
if not exist "!DST!" (
  echo There is no dbghelp.dll next to the game's exe: the loader is not installed. Nothing to remove.
  goto done
)
set "ISOURS=0"
if defined H for %%k in (!KNOWN!) do if /i "!H!"=="%%k" set "ISOURS=1"
rem legacy: the loader of the old version 19 (when the mod was called zar-coop; SHA-256 below) is also recognised, so a leftover old loader can still be removed. Any other file is refused.
if defined H if /i "!H!"=="BA69F7E00EF953D3835FDE95A95EED59F72D5298844B13257BF491BA5783C82F" set "ISOURS=1"
if "!ISOURS!"=="0" (
  echo The dbghelp.dll next to the game's exe is NOT this mod's loader, so it was left alone:
  echo     !DST!
  goto fail
)
del /f /q "!DST!" >nul 2>&1
if exist "!DST!" (
  echo Could not delete !DST!
  echo If the game is running, close it ^(also in Steam^) and run Remove again. If the folder is under "Program Files" and Windows refuses,
  echo run Remove.cmd as administrator yourself ^(right-click^). Remove never asks for administrator rights on its own.
  goto fail
)
echo Removed the loader: !DST!
:done
if exist "!GAME!\zar-multiplayer-READ-ME-FIRST.txt" (
  del /f /q "!GAME!\zar-multiplayer-READ-ME-FIRST.txt" >nul 2>&1
  if not exist "!GAME!\zar-multiplayer-READ-ME-FIRST.txt" echo Removed the note: !GAME!\zar-multiplayer-READ-ME-FIRST.txt
)
echo.
echo The game is back to normal. You can now delete the folder   !MOD!
echo yourself ^(this script cannot delete the folder it runs from^). Your game files were not touched; if you set up router
echo port forwarding or a firewall rule for the mod, remove those yourself.
echo.
pause
exit /b 0
:wrongplace
echo This does not look like the right place.
echo   Remove.cmd is in:       !MOD!
echo   it expected the game's zombies-arent-real.exe here:  !GAME!
echo Run Remove.cmd from   ^<game folder^>\mods\zar-multiplayer\ .
:fail
echo.
pause
exit /b 1
