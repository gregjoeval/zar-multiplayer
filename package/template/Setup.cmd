@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem ---------------------------------------------------------------------------------------------------------------------------------------------------------
rem Setup.cmd - OPTIONAL since version 13 (the zip already puts dbghelp.dll next to the game and brings a ready zar.ini; to host use "Host a session.cmd").
rem Run it (double-click) from <game folder>\mods\zar-coop\ . If the loader is already in place (the normal case) it leaves it alone; if it is missing it copies
rem ONE file: loader\dbghelp.dll -> <game folder>\dbghelp.dll. If zar.ini is missing it asks a few questions and writes it. It changes no other game file, no registry,
rem no firewall, no Windows setting, and needs no administrator rights. Remove.cmd undoes it. What the files do: WHAT-IT-DOES.txt.
rem ---------------------------------------------------------------------------------------------------------------------------------------------------------
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("!MOD!\..\..") do set "GAME=%%~fI"
for %%I in ("!GAME!\mods\zar-coop") do set "EXPECT=%%~fI"
set "EXE=!GAME!\zombies-arent-real.exe"
set "SRC=!MOD!\loader\dbghelp.dll"
set "DST=!GAME!\dbghelp.dll"

echo.
echo === Zombies Aren't Real co-op mod: Setup ^(optional: the zip already did the installing^) ===
echo.
if /i not "!MOD!"=="!EXPECT!" goto wrongplace
if not exist "!EXE!" goto wrongplace
if not exist "!SRC!" ( echo The file loader\dbghelp.dll is missing from this folder: unzip the package again. & goto fail )
if not exist "!MOD!\version.txt" ( echo version.txt is missing from this folder: unzip the package again. & goto fail )

rem --- expected hashes (version.txt) ---
set "WANT_EXE=" & set "KNOWN="
for /f "usebackq tokens=1,* delims==" %%a in ("!MOD!\version.txt") do (
  if /i "%%a"=="exe-sha256" set "WANT_EXE=%%b"
  if /i "%%a"=="loader-sha256" set "KNOWN=!KNOWN! %%b"
)
set "H_SRC=" & call :hash "!SRC!" H_SRC
if not defined WANT_EXE ( echo version.txt has no exe-sha256 line. & goto fail )
if not defined H_SRC ( echo Could not compute a file hash ^(certutil missing?^). & goto fail )

rem --- is this the game version the mod was built for? (a different version is not blocked: the mod simply stays dormant) ---
set "H_EXE=" & call :hash "!EXE!" H_EXE
if /i "%H_EXE%"=="%WANT_EXE%" (
  echo Game version: OK ^(zombies-arent-real.exe matches the version this mod was built for^).
) else (
  echo.
  echo *** WARNING: your zombies-arent-real.exe is a DIFFERENT version than this mod was built for. ***
  echo     yours:    %H_EXE%
  echo     expected: %WANT_EXE%
  echo The mod checks the game's code before it touches anything and switches itself OFF on a version it does not know ^(the title bar says so^):
  echo the game keeps working as a solo game, but co-op through the mod stays off until an updated mod is installed.
  echo Installing is harmless. Setup continues.
  echo.
)

rem --- an existing dbghelp.dll next to the exe: only ours may be replaced ---
set "ALREADY=0"
if exist "!DST!" (
  set "H_DST=" & call :hash "!DST!" H_DST
  set "ISOURS=0"
  for %%k in (!KNOWN!) do if /i "!H_DST!"=="%%k" set "ISOURS=1"
  if "!ISOURS!"=="0" (
    echo.
    echo STOPPED: there is already a dbghelp.dll next to the game's exe, and it is not this mod's loader:
    echo     !DST!
    echo Setup will not overwrite it ^(it may belong to another mod or tool^). Nothing was changed.
    echo Rename or move that file yourself if you are sure you do not need it, then run Setup again.
    goto fail
  )
  if /i "!H_DST!"=="!H_SRC!" set "ALREADY=1"
)
if "%ALREADY%"=="1" (
  echo Loader: already in place ^(same file as the one in this folder^). Nothing to copy.
) else (
  copy /y "!SRC!" "!DST!" >nul 2>&1
  set "H_DST=" & call :hash "!DST!" H_DST
  if /i not "!H_DST!"=="!H_SRC!" (
    echo.
    echo STOPPED: could not copy the loader to !DST!
    echo - If the game is running, close it ^(also in Steam^) and run Setup again.
    echo - If the game folder is under "Program Files" and Windows refuses writing there, either right-click Setup.cmd and
    echo   choose "Run as administrator" yourself, or copy the whole game folder to a place you own and run Setup from there.
    echo   Setup never asks for or uses administrator rights on its own.
    goto fail
  )
  echo Loader: installed ^(!DST!^).
)

rem --- settings ---
if exist "!MOD!\zar.ini" (
  echo Settings: zar.ini already exists and was left unchanged. To change them edit it with Notepad
  echo           ^(role = off / host / guest / steam-observe^), or delete it and run Setup again. To host, "Host a session.cmd" is easier.
  for /f "tokens=1,* delims==" %%a in ('findstr /b /i /c:"role" "!MOD!\zar.ini"') do echo           current: role =%%b
  goto done
)
call :ask_settings
goto done

:ask_settings
echo.
echo What do you want to do?
echo   1 = HOST the co-op game ^(friends join you; "Host a session.cmd" does this better and also makes the zip for your friends^)
echo   2 = JOIN a friend's game ^(guest^)
echo   3 = leave the mod switched OFF for now ^(you can change zar.ini later^)
echo   4 = observe a normal Steam co-op session ^(for testing; changes nothing^)
set "ROLE=off" & set "BIND=" & set "KEY=" & set "HOSTADDR="
set "TRIES=0"
:ask_role
set "ANS=" & set /p "ANS=Your choice (1/2/3/4): "
if "%ANS%"=="1" goto role_host
if "%ANS%"=="2" goto role_guest
if "%ANS%"=="3" goto write_ini
if "%ANS%"=="4" goto role_observe
set /a TRIES+=1
if %TRIES% GEQ 5 ( echo No valid answer: leaving the mod OFF. & goto write_ini )
goto ask_role

:role_observe
rem role = steam-observe: the mod only WRITES A LOG of what the game and Steam do in a normal 2-player Steam co-op session (README.txt, HELPING TEST). It changes nothing in the game.
set "ROLE=steam-observe"
goto write_ini

:role_host
set "ROLE=host"
set "ANS=" & set /p "ANS=Will friends join from OTHER PCs (y/n)? [n = this PC only, for testing]: "
if /i "%ANS%"=="y" (
  set "BIND=0.0.0.0"
  call :genkey
  echo.
  echo A key was made for your session: !KEY!
  echo Give it to your friends together with your address ^(see README.txt, NETWORK^). It is a door lock, not encryption.
)
goto write_ini

:role_guest
set "ROLE=guest"
set "TRIES=0"
:ask_addr
set "ANS=" & set /p "ANS=The host's address (IP address or name, without a port number): "
if not defined ANS goto addr_again
echo "!ANS!"| findstr /r /c:"^\"[A-Za-z0-9._-][A-Za-z0-9._-]*\"$" >nul && ( set "HOSTADDR=!ANS!" & goto ask_key )
echo Only letters, digits, dot, dash and underscore are allowed.
:addr_again
set /a TRIES+=1
if %TRIES% GEQ 5 ( echo No valid address: leaving the mod OFF. Edit zar.ini later. & set "ROLE=off" & goto write_ini )
goto ask_addr
:ask_key
set "ANS=" & set /p "ANS=The key the host gave you (empty if none): "
if defined ANS (
  echo "!ANS!"| findstr /r /c:"^\"[A-Za-z0-9._-][A-Za-z0-9._-]*\"$" >nul && ( set "KEY=!ANS!" ) || echo That key has characters that are not allowed ^(letters, digits, dot, dash, underscore^): ignored. Edit zar.ini.
)
goto write_ini

:write_ini
> "!MOD!\zar.ini" echo ; zar.ini - written by Setup.cmd. All options are explained in zar.ini.example. Edit with Notepad, save, start the game again.
>> "!MOD!\zar.ini" echo role = %ROLE%
if defined BIND >> "!MOD!\zar.ini" echo bind = %BIND%
if defined HOSTADDR >> "!MOD!\zar.ini" echo host = %HOSTADDR%
if defined KEY >> "!MOD!\zar.ini" echo key = %KEY%
if "%ROLE%"=="off" (
  >> "!MOD!\zar.ini" echo ; To use the mod change the role line above to: role = host   or   role = guest   ^(or role = steam-observe for the Steam test in README.txt^)
  >> "!MOD!\zar.ini" echo ; guest: also remove the ';' in front of 'host =' and 'key =' below and fill them in.
  >> "!MOD!\zar.ini" echo ;host = 192.168.1.20
  >> "!MOD!\zar.ini" echo ;key = the-key-from-the-host
)
echo.
echo Settings written to !MOD!\zar.ini  ^(role = %ROLE%^).
exit /b 0

:genkey
set "KEY="
set "TMPK=%TEMP%\zar-key-%RANDOM%%RANDOM%.tmp"
> "%TMPK%" echo %RANDOM%%RANDOM%%RANDOM% %TIME% %RANDOM% %DATE% %RANDOM%%RANDOM%
set "KH=" & call :hash "%TMPK%" KH
del "%TMPK%" >nul 2>&1
if defined KH ( set "KEY=!KH:~0,12!" ) else ( set "KEY=%RANDOM%%RANDOM%%RANDOM%" )
exit /b 0

:hash
rem :hash <file> <variable>   SHA-256 of a file (certutil, part of Windows) into the variable, upper/lower case as certutil prints it, without spaces
set "%~2="
for /f "skip=1 delims=" %%h in ('certutil -hashfile "%~1" SHA256 2^>nul ^| findstr /v /c:"CertUtil"') do if not defined %~2 set "%~2=%%h"
if defined %~2 call set "%~2=%%%~2: =%%"
exit /b 0

:done
echo.
echo Done. Next: start the game from Steam as usual.
echo   - role = off: the game behaves exactly as without the mod.
echo   - role = host / guest: see README.txt ^(how to host, how to join, network^).
echo   - role = steam-observe: the game runs as normal; the mod only writes a log. See README.txt, HELPING TEST: STEAM OBSERVE MODE.
echo To switch the mod off without removing it: set  role = off  in !MOD!\zar.ini .  To remove it: run Remove.cmd.
echo.
pause
exit /b 0

:wrongplace
echo This does not look like the right place.
echo   Setup.cmd is in:        !MOD!
echo   it expected the game's zombies-arent-real.exe here:  !GAME!
echo.
echo Drag the zip's contents INTO THE GAME FOLDER ^(in Steam: right-click the game, Manage, Browse local files^), so that this file
echo ends up as   ^<game folder^>\mods\zar-coop\Setup.cmd   and zombies-arent-real.exe is two folders above it. Then run Setup again.
goto fail

:fail
echo.
pause
exit /b 1
