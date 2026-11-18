@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem Stop hosting.cmd - sets  role = off  in zar.ini (the mod then does nothing at all). Your key and other settings stay; zar.ini is saved as zar.ini.backup-N first.
rem Run it from <game folder>\mods\zar-coop\ . No game file, registry, firewall or router setting is touched; no administrator rights are used.
rem Unattended use (for tests): set ZAR_NOPAUSE=1.
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("!MOD!\..\..") do set "GAME=%%~fI"
for %%I in ("!GAME!\mods\zar-coop") do set "EXPECT=%%~fI"
echo.
echo === Zombies Aren't Real co-op mod: stop hosting ===
echo.
if /i not "!MOD!"=="!EXPECT!" goto wrongplace
if not exist "!GAME!\zombies-arent-real.exe" goto wrongplace
( > "!MOD!\.zar-write-test.tmp" echo test ) 2>nul
if not exist "!MOD!\.zar-write-test.tmp" goto notwritable
del /f /q "!MOD!\.zar-write-test.tmp" >nul 2>&1
set "BKN=0"
if exist "!MOD!\zar.ini" (
  set "BKN=1"
  call :backup
  if not defined BKDONE ( echo Could not save the backup of zar.ini: nothing was changed. & goto fail )
  findstr /v /b /i /r /c:"role *=" "!MOD!\zar.ini" > "!MOD!\zar.ini.new"
) else (
  > "!MOD!\zar.ini.new" echo ; zar.ini - written by "Stop hosting.cmd".
)
>> "!MOD!\zar.ini.new" echo role = off
move /y "!MOD!\zar.ini.new" "!MOD!\zar.ini" >nul
if errorlevel 1 ( echo Could not write zar.ini. & goto fail )
echo role = off is set in zar.ini. The mod does nothing now ^(from the next start of the game^).
if not "!BKN!"=="0" echo Your previous zar.ini was saved as zar.ini.backup-!BKN!
echo To host again: double-click "Host a session.cmd" ^(your key is kept^). Remember to remove any router port forwarding you set up.
echo.
if not defined ZAR_NOPAUSE pause
exit /b 0
:backup
set "BKDONE="
:bk1
if exist "!MOD!\zar.ini.backup-!BKN!" ( set /a BKN+=1 & goto bk1 )
copy /y "!MOD!\zar.ini" "!MOD!\zar.ini.backup-!BKN!" >nul 2>&1
if exist "!MOD!\zar.ini.backup-!BKN!" set "BKDONE=1"
exit /b 0
:wrongplace
echo This does not look like the right place.
echo   This file is in:        !MOD!
echo   it expected the game's zombies-arent-real.exe two folders above:  !GAME!
echo Run it from   ^<game folder^>\mods\zar-coop\ .
goto fail
:notwritable
echo This folder is not writable for this user:  !MOD!
echo This script never asks for administrator rights. Run it as administrator yourself ^(right-click^) or edit zar.ini with Notepad and set  role = off .
goto fail
:fail
echo.
if not defined ZAR_NOPAUSE pause
exit /b 1