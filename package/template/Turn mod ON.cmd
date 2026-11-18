@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem Turn mod ON.cmd - deletes the file DISABLED in this folder: the loader loads the mod again at the next start of the game (what it does is set by zar.ini, role = off does nothing).
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("!MOD!\..\..") do set "GAME=%%~fI"
for %%I in ("!GAME!\mods\zar-coop") do set "EXPECT=%%~fI"
if /i not "!MOD!"=="!EXPECT!" ( echo This file must stay in ^<game folder^>\mods\zar-coop\ . & goto fail )
if not exist "!GAME!\zombies-arent-real.exe" ( echo zombies-arent-real.exe was not found two folders above this file: wrong place. & goto fail )
if exist "!MOD!\DISABLED" del /f /q "!MOD!\DISABLED" >nul 2>&1
if exist "!MOD!\DISABLED" ( echo Could not delete the file DISABLED here: this folder is not writable for this user. & goto fail )
echo The co-op mod is now ON: it is loaded at the next start of the game ^(its settings are in zar.ini^). Double-click "Turn mod OFF.cmd" to switch it off.
if not defined ZAR_NOPAUSE timeout /t 6 >nul 2>&1
exit /b 0
:fail
if not defined ZAR_NOPAUSE pause
exit /b 1