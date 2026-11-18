@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem ---------------------------------------------------------------------------------------------------------------------------------------------------------
rem Host a session.cmd - for the HOST. Double-click it (it lives in <game folder>\mods\zar-coop\). It
rem   1. checks that it sits in a game folder and that the loader (dbghelp.dll) is in place,
rem   2. shows this PC's IPv4 addresses (from ipconfig) and lets you pick / type the address your friends will use,
rem   3. reuses the key already in your zar.ini (role host) or makes a random one,
rem   4. saves your zar.ini as zar.ini.backup-N and writes a new one: role = host, bind = 0.0.0.0, key = ...,
rem   5. builds send-to-friends\zar-coop-guest.zip (the shipped files + a zar.ini with role = guest, your address and the key; NEVER your logs, settings or backups),
rem   6. prints what to send your friends.
rem It changes no game file, no registry, no firewall / router / Windows setting, needs no administrator rights and uses only programs that are part of Windows
rem (ipconfig, findstr, certutil, tar, copy). Undo: Stop hosting.cmd.
rem Unattended use (for tests): set ZAR_HOST_ADDRESS=<address or list number>, ZAR_HOST_CONFIRM=y and ZAR_NOPAUSE=1 before running: no question is asked then.
rem ---------------------------------------------------------------------------------------------------------------------------------------------------------
set "MOD=%~dp0"
if "%MOD:~-1%"=="\" set "MOD=%MOD:~0,-1%"
for %%I in ("!MOD!\..\..") do set "GAME=%%~fI"
for %%I in ("!GAME!\mods\zar-coop") do set "EXPECT=%%~fI"
set "EXE=!GAME!\zombies-arent-real.exe"
set "DST=!GAME!\dbghelp.dll"
set "OUT=!MOD!\send-to-friends"
set "STG=!OUT!\_staging"
set "ZIP=!OUT!\zar-coop-guest.zip"

echo.
echo === Zombies Aren't Real co-op mod: host a session ===
echo.
if /i not "!MOD!"=="!EXPECT!" goto wrongplace
if not exist "!EXE!" goto wrongplace
if not exist "!MOD!\version.txt" ( echo version.txt is missing from this folder: install the zip again. & goto fail )
if not exist "!MOD!\zar-coop.dll" ( echo zar-coop.dll is missing from this folder: install the zip again. & goto fail )
if not exist "!MOD!\loader\dbghelp.dll" ( echo loader\dbghelp.dll is missing from this folder: install the zip again. & goto fail )
if not exist "!MOD!\dist-manifest.txt" ( echo dist-manifest.txt is missing from this folder: install the zip again. & goto fail )
if not exist "!MOD!\dist-files\guest-READ-ME-FIRST.txt" ( echo dist-files\guest-READ-ME-FIRST.txt is missing: install the zip again. & goto fail )

rem --- is the folder writable? (no elevation is ever requested) ---
( > "!MOD!\.zar-write-test.tmp" echo test ) 2>nul
if not exist "!MOD!\.zar-write-test.tmp" goto notwritable
del /f /q "!MOD!\.zar-write-test.tmp" >nul 2>&1

rem --- hashes: version.txt ---
set "KNOWN=" & set "WANT_MOD="
for /f "usebackq tokens=1,* delims==" %%a in ("!MOD!\version.txt") do (
  if /i "%%a"=="loader-sha256" set "KNOWN=!KNOWN! %%b"
  if /i "%%a"=="mod-sha256" set "WANT_MOD=%%b"
)
if not defined KNOWN ( echo version.txt has no loader hash. & goto fail )
if not defined WANT_MOD ( echo version.txt has no mod hash. & goto fail )

rem --- the loader must be in place next to the game's exe ---
if not exist "!DST!" goto noloader
set "H=" & call :hash "!DST!" H
set "ISOURS=0"
for %%k in (!KNOWN!) do if /i "!H!"=="%%k" set "ISOURS=1"
if "!ISOURS!"=="0" (
  echo STOPPED: the dbghelp.dll next to the game's exe is NOT this mod's loader:
  echo     !DST!
  echo Another mod or tool may be installed there. Nothing was changed.
  goto fail
)
echo Loader: in place ^(!DST!^).
rem --- the files that go into the guest zip must be the shipped ones (so friends get exactly what you have) ---
set "H=" & call :hash "!MOD!\loader\dbghelp.dll" H
set "ISOURS=0"
for %%k in (!KNOWN!) do if /i "!H!"=="%%k" set "ISOURS=1"
if "!ISOURS!"=="0" ( echo loader\dbghelp.dll was changed ^(its hash is not in version.txt^): install the zip again. & goto fail )
set "H=" & call :hash "!MOD!\zar-coop.dll" H
if /i not "!H!"=="!WANT_MOD!" ( echo zar-coop.dll was changed ^(its hash is not the one in version.txt^): install the zip again. & goto fail )
if exist "!MOD!\DISABLED" (
  echo NOTE: the mod is switched OFF ^(the file DISABLED exists^). Double-click "Turn mod ON.cmd" before you start the game to host.
)
where tar >nul 2>&1
if errorlevel 1 goto notar

rem --- the address friends will use ---
set "NADDR=0" & set "ADAPTER="
for /f "delims=" %%L in ('ipconfig ^| findstr /r /c:"^[A-Za-z].*:$" /c:"IPv4"') do (
  set "LINE=%%L"
  if not "!LINE:~0,1!"==" " (
    set "ADAPTER=!LINE:~0,-1!"
  ) else (
    for /f "tokens=2 delims=:" %%A in ("!LINE!") do for /f "tokens=1" %%B in ("%%A") do (
      echo %%B| findstr /b /c:"169.254." >nul || (
        set /a NADDR+=1
        set "ADDR!NADDR!=%%B"
        set "ADAP!NADDR!=!ADAPTER!"
      )
    )
  )
)
echo.
if "!NADDR!"=="0" (
  echo No network address was found on this PC ^(ipconfig showed none^). You can still type one below.
) else (
  echo This PC's IPv4 addresses:
  for /l %%i in (1,1,!NADDR!) do echo   %%i^)  !ADDR%%i!      ^(!ADAP%%i!^)
)
echo.
echo Which address will your friends use to reach you?
echo   - same home network: the 192.168.x.x / 10.x.x.x address of your network adapter
echo   - a virtual-LAN tool: the address that tool shows
echo   - over the internet: your PUBLIC address ^(search "what is my IP" in a browser^) plus port forwarding, see README.txt NETWORK
set "HOSTADDR=" & set "TRIES=0"
:ask_addr
set "ANS="
if defined ZAR_HOST_ADDRESS ( set "ANS=!ZAR_HOST_ADDRESS!" ) else set /p "ANS=Type the number from the list, or type an address: "
if not defined ANS goto addr_again
echo "!ANS!"| findstr /r /c:"^\"[0-9][0-9]*\"$" >nul
if not errorlevel 1 (
  if !ANS! GEQ 1 if !ANS! LEQ !NADDR! ( for %%i in (!ANS!) do set "HOSTADDR=!ADDR%%i!" )
  if not defined HOSTADDR echo There is no number !ANS! in the list.
  if defined HOSTADDR goto addr_ok
  goto addr_again
)
echo "!ANS!"| findstr /r /c:"^\"[A-Za-z0-9._-][A-Za-z0-9._-]*\"$" >nul
if errorlevel 1 ( echo Only letters, digits, dot, dash and underscore are allowed. & goto addr_again )
set "HOSTADDR=!ANS!"
:addr_ok
echo !HOSTADDR!| findstr /b /i /c:"127." /c:"0.0.0.0" /c:"localhost" >nul
if not errorlevel 1 (
  echo !HOSTADDR! only works on this PC: friends cannot reach you with it.
  set "HOSTADDR="
  goto addr_again
)
goto addr_done
:addr_again
if defined ZAR_HOST_ADDRESS ( echo The address in ZAR_HOST_ADDRESS is not usable. & goto fail )
set /a TRIES+=1
if !TRIES! GEQ 5 ( echo No usable address. Nothing was changed. & goto fail )
goto ask_addr
:addr_done

rem --- the key: reuse the host's own key, else make one ---
set "OLDROLE=" & set "OLDKEY="
if exist "!MOD!\zar.ini" (
  for /f "usebackq tokens=1,* delims==" %%a in (`findstr /b /i /r /c:"role *=" "!MOD!\zar.ini"`) do if not defined OLDROLE for /f "tokens=1" %%v in ("%%b") do set "OLDROLE=%%v"
  for /f "usebackq tokens=1,* delims==" %%a in (`findstr /b /i /r /c:"key *=" "!MOD!\zar.ini"`) do if not defined OLDKEY for /f "tokens=1" %%v in ("%%b") do set "OLDKEY=%%v"
)
set "KEY=" & set "KEYNOTE=a new key was made"
if defined OLDKEY (
  set "OK=0"
  if /i "!OLDROLE!"=="host" set "OK=1"
  if /i "!OLDROLE!"=="off" set "OK=1"
  if /i "!OLDROLE!"=="menu" set "OK=1"
  if "!OK!"=="1" (
    echo "!OLDKEY!"| findstr /r /c:"^\"[A-Za-z0-9._-][A-Za-z0-9._-]*\"$" >nul && ( set "KEY=!OLDKEY!" & set "KEYNOTE=your existing key is kept" )
  )
)
if not defined KEY call :genkey
if not defined KEY ( echo Could not make a key. & goto fail )

echo.
echo About to do this:
echo   - save your current zar.ini ^(if any^) as zar.ini.backup-N
echo   - write zar.ini: role = host, bind = 0.0.0.0, key ^(!KEYNOTE!^)
echo   - make !ZIP!
echo     for friends, with host address !HOSTADDR!
if defined ZAR_HOST_CONFIRM ( set "ANS=!ZAR_HOST_CONFIRM!" ) else set /p "ANS=Go ahead (y/n)? "
if /i not "!ANS!"=="y" ( echo Nothing was changed. & goto done_nothing )

rem --- 1. backup + host zar.ini ---
set "BKN=0"
if exist "!MOD!\zar.ini" (
  set "BKN=1"
  call :backup
  if not defined BKDONE ( echo Could not save the backup of zar.ini: nothing was changed. & goto fail )
)
> "!MOD!\zar.ini" echo ; zar.ini - written by "Host a session.cmd" ^(host^). Your earlier settings, if any: zar.ini.backup-N. All options: zar.ini.example.
>> "!MOD!\zar.ini" echo role = host
>> "!MOD!\zar.ini" echo bind = 0.0.0.0
>> "!MOD!\zar.ini" echo key = !KEY!
if not exist "!MOD!\zar.ini" ( echo Could not write zar.ini. & goto fail )

rem --- 2. the guest package, built from the shipped files listed in dist-manifest.txt (never logs, never your zar.ini, never backups) ---
if exist "!STG!" rd /s /q "!STG!" >nul 2>&1
mkdir "!STG!\mods\zar-coop" >nul 2>&1
if not exist "!STG!\mods\zar-coop" ( echo Could not create !STG! & goto fail )
copy /y "!MOD!\loader\dbghelp.dll" "!STG!\dbghelp.dll" >nul || ( echo copy failed & goto fail )
copy /y "!MOD!\dist-files\guest-READ-ME-FIRST.txt" "!STG!\zar-coop-READ-ME-FIRST.txt" >nul || ( echo copy failed & goto fail )
set "STAGEFAIL="
for /f "usebackq delims=" %%F in ("!MOD!\dist-manifest.txt") do call :stage "%%F"
if defined STAGEFAIL ( echo A file listed in dist-manifest.txt could not be copied: !STAGEFAIL! & goto fail )
> "!STG!\mods\zar-coop\zar.ini" echo ; zar.ini - made by your host. role = guest, the host's address and the session key; everything else is the default ^(zar.ini.example lists the options^).
>> "!STG!\mods\zar-coop\zar.ini" echo role = guest
>> "!STG!\mods\zar-coop\zar.ini" echo host = !HOSTADDR!
>> "!STG!\mods\zar-coop\zar.ini" echo key = !KEY!
if exist "!ZIP!" del /f /q "!ZIP!" >nul 2>&1
tar -a -c -f "!ZIP!" -C "!STG!" dbghelp.dll zar-coop-READ-ME-FIRST.txt mods
if errorlevel 1 ( echo tar could not make the zip. & goto fail )
rd /s /q "!STG!" >nul 2>&1
if not exist "!ZIP!" ( echo The zip was not created. & goto fail )
rem safety net: look at the zip's own entry names: nothing private may be in it, and the guest zar.ini must be there
tar -tf "!ZIP!" | findstr /i /c:"logs/" /c:"backup" /c:"DISABLED" /c:"version-notice" /c:"send-to-friends" /c:"Host a session" /c:"Stop hosting" /c:".tmp" >nul
if not errorlevel 1 ( del /f /q "!ZIP!" >nul 2>&1 & echo Internal check failed: a file that must not be shared was in the zip. The zip was deleted. & goto fail )
tar -tf "!ZIP!" | findstr /x /i /c:"mods/zar-coop/zar.ini" >nul
if errorlevel 1 ( del /f /q "!ZIP!" >nul 2>&1 & echo Internal check failed: the guest zar.ini is not in the zip. The zip was deleted. & goto fail )

rem --- 3. what to send ---
set "MSG=!OUT!\message-to-friends.txt"
> "!MSG!" echo Here is the co-op mod for Zombies Aren't Real. Three steps:
>> "!MSG!" echo 1. In Steam: right-click the game, Manage, Browse local files. Leave that folder open.
>> "!MSG!" echo 2. Open zar-coop-guest.zip and drag EVERYTHING inside into that folder. If Windows asks to replace dbghelp.dll, stop and tell me.
>> "!MSG!" echo 3. Start the game from Steam AFTER I have started hosting. The title bar will say [GUEST] ... Not joining? Quit the game and start it again.
echo.
echo ============================================================================
echo Done.
echo   Your zar.ini is now: role = host, bind = 0.0.0.0, key set.
if "!BKN!"=="0" ( echo   ^(you had no zar.ini before^) ) else echo   Your previous zar.ini was saved as zar.ini.backup-!BKN!
echo.
echo SEND THIS FILE to each friend ^(it contains your address and the session key: send it privately^):
echo     !ZIP!
echo and paste this message:
echo ----------------------------------------------------------------------------
type "!MSG!"
echo ----------------------------------------------------------------------------
echo The message is also saved as !MSG!
echo.
echo YOU: make sure friends can reach TCP ports 27015-27017 on !HOSTADDR! ^(README.txt, NETWORK^), then start the game from Steam FIRST.
echo Windows Firewall may ask whether the game may use the network: that decision is yours. To stop hosting later: "Stop hosting.cmd".
echo ============================================================================
echo.
if not defined ZAR_NOPAUSE pause
exit /b 0

rem ------------------------------------------------------------------------------ subroutines
:backup
set "BKDONE="
:bk1
if exist "!MOD!\zar.ini.backup-!BKN!" ( set /a BKN+=1 & goto bk1 )
copy /y "!MOD!\zar.ini" "!MOD!\zar.ini.backup-!BKN!" >nul 2>&1
if exist "!MOD!\zar.ini.backup-!BKN!" set "BKDONE=1"
exit /b 0

:stage
rem :stage "<relative path>"  copies <mod folder>\<path> to <staging>\mods\zar-coop\<path>
set "REL=%~1"
set "S=!MOD!\!REL!"
set "D=!STG!\mods\zar-coop\!REL!"
if not exist "!S!" ( set "STAGEFAIL=!REL!" & exit /b 1 )
for %%D in ("!D!") do if not exist "%%~dpD" mkdir "%%~dpD" >nul 2>&1
copy /y "!S!" "!D!" >nul 2>&1
if not exist "!D!" set "STAGEFAIL=!REL!"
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
rem :hash <file> <variable>   SHA-256 of a file (certutil, part of Windows) into the variable, without spaces
set "%~2="
for /f "skip=1 delims=" %%h in ('certutil -hashfile "%~1" SHA256 2^>nul ^| findstr /v /c:"CertUtil"') do if not defined %~2 set "%~2=%%h"
if defined %~2 call set "%~2=%%%~2: =%%"
exit /b 0

rem ------------------------------------------------------------------------------ messages
:wrongplace
echo This does not look like the right place.
echo   This file is in:        !MOD!
echo   it expected the game's zombies-arent-real.exe two folders above:  !GAME!
echo Install the zip into the game folder first ^(in Steam: right-click the game, Manage, Browse local files; drag the zip's contents in^),
echo then run "Host a session.cmd" from   ^<game folder^>\mods\zar-coop\ .
goto fail

:noloader
echo The loader ^(dbghelp.dll^) is not next to the game's exe:
echo     !DST!
echo Drag EVERYTHING from the zip into the game folder again ^(README.txt, FOR FRIENDS step 2^); the file dbghelp.dll must be there.
goto fail

:notwritable
echo This folder is not writable for this user:
echo     !MOD!
echo Windows may protect it ^(for example a game folder under "Program Files"^). This script never asks for administrator rights.
echo Either right-click it and choose "Run as administrator" yourself, or copy the whole game folder to a place you own and use that copy.
goto fail

:notar
echo tar.exe was not found. It is part of Windows 10 ^(version 1803 and later^) and Windows 11. This PC seems to lack it, so the zip cannot be made here.
goto fail

:fail
echo.
if not defined ZAR_NOPAUSE pause
exit /b 1

:done_nothing
echo.
if not defined ZAR_NOPAUSE pause
exit /b 0
