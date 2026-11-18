@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem Turn mod OFF.cmd - creates the file DISABLED in this folder: the loader then does not load the mod at the next start of the game (the game runs exactly as without it).
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("!MOD!\..\..") do set "GAME=%%~fI"
for %%I in ("!GAME!\mods\zar-coop") do set "EXPECT=%%~fI"
if /i not "!MOD!"=="!EXPECT!" ( echo This file must stay in ^<game folder^>\mods\zar-coop\ . & goto fail )
if not exist "!GAME!\zombies-arent-real.exe" ( echo zombies-arent-real.exe was not found two folders above this file: wrong place. & goto fail )
( > "!MOD!\DISABLED" echo This file switches the co-op mod off: the loader skips the mod while it exists. Delete it or double-click "Turn mod ON.cmd". ) 2>nul
if not exist "!MOD!\DISABLED" ( echo Could not create the file DISABLED here: this folder is not writable for this user. & goto fail )
echo The co-op mod is now OFF: from the next start the game runs without it. Double-click "Turn mod ON.cmd" to switch it on again.
if not defined ZAR_NOPAUSE timeout /t 6 >nul 2>&1
exit /b 0
:fail
if not defined ZAR_NOPAUSE pause
exit /b 1