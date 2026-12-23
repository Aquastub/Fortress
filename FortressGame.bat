@echo off
rem Starts OT6.5 with FortressGame: the backend (on the host's PC), the game through its FortniteLauncher.exe, and FortressGame
rem loaded into it as soon as it starts. Expects next to each other: "Fortnite (2252016-3240987)", this folder and,
rem on the host's PC, the backend (Fortress-Backend). A small menu first. Whose backend (out\play-on.txt): by itself, a
rem friend's found on the network (Radmin VPN, a LAN; tools\discover.js), else this PC's own ("auto"); a friend's by
rem address; or always this PC's ("host"). The one chosen goes in out\backend.txt for FortressGame's DLL, and the patch pak is
rem rebuilt whenever it changes. New accounts play the tutorial automatically.
setlocal DisableDelayedExpansion
title FortressGame
rem Colours for the menu: Windows 10 and later draw them (ESC comes from prompt's $E); older ones get plain text.
set "ESC="
ver | findstr /c:"Version 10." >nul && for /f %%e in ('echo prompt $E^| cmd') do set "ESC=%%e"
set "C=" & set "G=" & set "Y=" & set "D=" & set "R=" & set "ON=" & set "OFF="
if defined ESC (
  set "C=%ESC%[96m"
  set "G=%ESC%[92m"
  set "Y=%ESC%[93m"
  set "D=%ESC%[90m"
  set "R=%ESC%[0m"
  set "ON=%ESC%[30;102m"
  set "OFF=%ESC%[30;103m"
)
call :banner
set "LIMBO=%~dp0"
set "OT65_HERO_PAIR_EXCLUSIONS=%LIMBO%out\hero-pair-exclusions.txt"
set "OT65_HERO_RENDER_REPORT=%LIMBO%out\hero-render55.txt"
rem Existing folder names and binaries remain compatible with prior installations.
set "OT65_PERMADEATH=1"
rem Offline debug currency offers are served only to loopback clients.
if not defined OT65_DEBUG_VBUCKS set "OT65_DEBUG_VBUCKS=1"
for %%i in ("%LIMBO%..") do set "ROOT=%%~fi"
set "GAME=%ROOT%\Fortnite (2252016-3240987)"
set "BIN=%GAME%\FortniteGame\Binaries\Win32"
if not exist "%BIN%\FortniteLauncher.exe" (
  echo The OT6.5 build isn't next to FortressGame: expected "%GAME%"
  goto end
)
if not exist "%LIMBO%out\injector.exe" (
  echo No out\injector.exe: build FortressGame ^(build.bat^) or download a release.
  goto end
)
rem The patch pak can't be rebuilt while the game has it open.
tasklist /fi "imagename eq FortniteClient-Win64-Shipping.exe" | findstr /i "FortniteClient" >nul && (
  echo The game is already running - close it first.
  goto end
)
rem Hero expansion update 45 is source-only until the local x86 DLL is rebuilt.
rem Never silently launch the previous DLL, including when extracted over an older copy.
set "NEEDAMPBUILD="
if not exist "%LIMBO%out\polish58-v1.built" set "NEEDAMPBUILD=1"
if not exist "%LIMBO%out\gameserver.dll" set "NEEDAMPBUILD=1"
if defined NEEDAMPBUILD (
  echo Building FortressGame gameplay update 58...
  call "%LIMBO%build.bat"
  if errorlevel 1 (
    echo Hotfix build failed. The old DLL will not be launched.
    echo See UPDATE58_STATUS.md for prerequisites.
    goto end
  )
)
if not exist "%LIMBO%out\polish58-v1.built" goto end
if not exist "%LIMBO%out\gameserver.dll" goto end

rem Node.js builds the patch pak (and runs the backend on the host's PC).
call :node || goto end

rem Updates from GitHub's latest releases (tools\update.js): Limbo, and this PC's backend while it isn't running. When
rem this file itself was replaced, it starts again in a new window; all on one line, which cmd has read whole before the
rem file changes under it.
rem Automatic updates disabled for this local patch (they can overwrite patched files).
if /i "%LIMBO_ENABLE_UPDATES%"=="1" (
  node "%LIMBO%tools\update.js" "%LIMBO%." "%ROOT%"
)
set "VERSION="
if exist "%LIMBO%VERSION" set /p VERSION=<"%LIMBO%VERSION"

:menu
rem Whose backend: out\play-on.txt says "auto" (a friend's found on the network, the one with players online first,
rem else this PC's), "host" (this PC's) or a friend's address. Before it existed, out\backend.txt held that address.
set "ADDRESS=127.0.0.1:3551"
set "FOUND="
set "CHOICE=auto"
if not exist "%LIMBO%out\play-on.txt" if exist "%LIMBO%out\backend.txt" copy /y "%LIMBO%out\backend.txt" "%LIMBO%out\play-on.txt" >nul
if exist "%LIMBO%out\play-on.txt" set /p CHOICE=<"%LIMBO%out\play-on.txt"
set "MODE=friend"
if "%CHOICE%"=="" set "MODE=auto"
if /i "%CHOICE%"=="auto" set "MODE=auto"
if /i "%CHOICE%"=="host" set "MODE=host"
if "%MODE%"=="friend" for /f "usebackq delims=" %%a in (`node "%LIMBO%tools\build-patch-pak.js" --address "%LIMBO%out\play-on.txt"`) do set "ADDRESS=%%a"
if "%MODE%"=="auto" (
  cls
  call :banner
  echo  Looking for a friend's game on your network...
)
if "%MODE%"=="auto" for /f "usebackq tokens=1,*" %%a in (`node "%LIMBO%tools\discover.js"`) do if not defined FOUND (
  set "ADDRESS=%%a"
  set "FOUND=%%b"
)
set "REMOTE=1"
echo %ADDRESS%| findstr /b /i "127.0.0.1 localhost" >nul && set "REMOTE="

rem Permadeath is enabled by default for local regular solo missions.
rem The screen, drawn afresh after every key.
cls
call :banner
if defined VERSION echo  %D%FortressGame %VERSION% - local restoration%R%
if defined VERSION echo.
if "%MODE%"=="friend" echo  %C%SERVER%R%    your friend's, at %ADDRESS%
if "%MODE%"=="host" echo  %C%SERVER%R%    this PC hosts - friends can join you
if "%MODE%"=="auto" if defined FOUND echo  %C%SERVER%R%    your friend's, found on your network: %FOUND% - %ADDRESS%
if "%MODE%"=="auto" if not defined FOUND echo  %C%SERVER%R%    this PC hosts - no friend's game on your network yet
echo.
echo  %Y%======================================================================%R%
echo  %Y%======================================================================%R%
echo.
if defined REMOTE echo  %Y%PERMADEATH%R%   controlled by the remote host
if not defined REMOTE if "%OT65_PERMADEATH%"=="1" echo  %Y%PERMADEATH%R%   %ON% ON %R%   solo mission death permanently removes hero
echo    %G%Enter%R%   start the game
echo    J       join a friend by the address their FortressGame window shows
echo    H       always host on this PC
if "%MODE%"=="auto" echo    R       look for a friend's game again
if not "%MODE%"=="auto" echo    A       find a friend's game on the network by itself ^(Radmin VPN, LAN^)
echo.
set "PICK="
set /p "PICK=  > "
if /i "%PICK%"=="J" goto join
if /i "%PICK%"=="H" goto host
if /i "%PICK%"=="A" goto auto
if not "%PICK%"=="" goto menu
goto start


:join
set "FRIEND="
echo.
set /p "FRIEND=  Your friend's address (like 26.12.34.56): "
if not "%FRIEND%"=="" >"%LIMBO%out\play-on.txt" echo %FRIEND%
goto menu

:host
>"%LIMBO%out\play-on.txt" echo host
goto menu

:auto
>"%LIMBO%out\play-on.txt" echo auto
goto menu

:start
cls
call :banner
rem FortressGame's DLL talks to the same backend (out\backend.txt). The patch pak points the game at it; built again only when
rem the address changed.
>"%LIMBO%out\backend.txt" echo %ADDRESS%
node "%LIMBO%tools\build-patch-pak.js" --if-needed %ADDRESS%
if errorlevel 1 (
  echo Could not build the patch pak - see the messages above.
  goto end
)

if defined REMOTE goto launch
netstat -an | findstr /r /c:":3551 .*LISTENING" >nul && goto hosting
set "BACKEND="
if not defined BACKEND if exist "%ROOT%\Fortress-Backend\index.js" set "BACKEND=%ROOT%\Fortress-Backend"
if not defined BACKEND if exist "%ROOT%\Fortress-Backend-main\index.js" set "BACKEND=%ROOT%\Fortress-Backend-main"
if not defined BACKEND if exist "%ROOT%\Fortify-Alpha-main\index.js" set "BACKEND=%ROOT%\Fortify-Alpha-main"
if not defined BACKEND if exist "%LIMBO%Fortress-Backend\index.js" set "BACKEND=%LIMBO%Fortress-Backend"
if not defined BACKEND (
  echo No backend folder ^(Fortress-Backend^) next to FortressGame.
  goto end
)

findstr /c:"\"mongoose\"" "%BACKEND%\package.json" >nul && (
  echo This backend is an old version that needs MongoDB. Get the new Fortress-Backend.zip from
  echo https://github.com/ArielS-gif/Fortress-Backend/releases and put it in place of "%BACKEND%".
  goto end
)

rem A freshly downloaded backend has no packages and no .env yet: install them and make a fresh one the first time.
if not exist "%BACKEND%\node_modules\dotenv-safe" (
  echo Installing the backend's packages ^(first time only^)...
  pushd "%BACKEND%"
  call npm install --no-audit --no-fund --loglevel=error
  popd
)
if not exist "%BACKEND%\node_modules\dotenv-safe" (
  echo Could not install the backend's packages - see the messages above.
  goto end
)
if exist "%BACKEND%\.env" goto envready
set "SECRET="
for /f "usebackq delims=" %%s in (`node -p "require('crypto').randomBytes(32).toString('hex')"`) do set "SECRET=%%s"
>"%BACKEND%\.env" (
  echo PORT=3551
  echo JWT_SECRET=%SECRET%
)
echo Made the backend's settings ^(.env^).
:envready

echo Starting the backend...
start "FortressGame backend" cmd /k "cd /d "%BACKEND%" && node --max-old-space-size=8192 index.js"
for /l %%i in (1,1,20) do (
  netstat -an | findstr /r /c:":3551 .*LISTENING" >nul && goto hosting
  timeout /t 1 /nobreak >nul
)
echo The backend is not listening on 3551 - check its window.
goto end

:hosting
rem Reject a stale backend and one launched without the shared render report path.
node -e "fetch('http://127.0.0.1:3551/fortnite/api/game/v2/ot65/hero-recruitment-policy').then(r=>r.json()).then(j=>{if(j.version!==57||j.unlimitedRecruitment!==true||j.reportConfigured!==true)process.exitCode=1}).catch(()=>process.exitCode=1)"
if errorlevel 1 (
  echo Update 57 backend or render report configuration is missing.
  echo Merge Update 57 Fortress-Backend files into the actual active backend, close its window and relaunch.
  goto end
)
rem Refuse to launch with a stale backend mode; never terminate an existing backend automatically.
node -e "fetch('http://127.0.0.1:3551/fortnite/api/game/v2/ot65/permadeath').then(r=>r.json()).then(j=>{if(typeof j.enabled!=='boolean'||j.enabled!==(process.env.OT65_PERMADEATH==='1'))process.exitCode=1}).catch(()=>process.exitCode=1)"
if errorlevel 1 (
  echo  Running backend does not confirm the selected permadeath mode.
  echo  Close the FortressGame backend window, ensure Update 24 backend files are installed, and relaunch.
  goto end
)
echo.
echo  Friends on your network ^(Radmin VPN, LAN^) find this game by themselves, or with J and one of these addresses:
node -e "for (const [name, list] of Object.entries(require('os').networkInterfaces())) for (const a of list) if (a.family === 'IPv4' && !a.internal) console.log('     ' + a.address + '   ' + name)"
echo  If Windows asks whether node or the game may use the network, allow it ^(private networks^).
echo.

:launch
rem Discover original player death animation assets read-only from installed PAK indexes.
node "%LIMBO%tools\death-assets.js" "%GAME%\FortniteGame\Content\Paks" "%LIMBO%out\death-assets.txt"
echo Launching OT6.5...
start "" /d "%BIN%" "%BIN%\FortniteLauncher.exe" -epicapp=Fortnite -epicenv=Prod -epicportal -epiclocale=en-us -skippatchcheck -DisableAIDespawning
rem FortressGame DLL goes in as soon as the game starts: chat logs in right after the game's own login and needs it by then.
"%LIMBO%out\injector.exe" --wait 60

:end
pause
exit /b

rem FortressGame launcher banner.
:banner
echo.
echo  %C%==============================================================%R%
echo  %C%                     FORTRESSGAME%R%
echo  %D%                 OT6.5 LOCAL RESTORATION%R%
echo  %C%==============================================================%R%
echo.
exit /b

rem Node.js runs the backend and builds the patch pak. Installs it with winget when it's missing.
:node
where node >nul 2>&1 && exit /b 0
if exist "%ProgramFiles%\nodejs\node.exe" goto nodepath
where winget >nul 2>&1 || goto nodemissing
echo Installing Node.js ^(Windows may ask for permission - click Yes^)...
winget install -e --id OpenJS.NodeJS.LTS --source winget --silent --accept-package-agreements --accept-source-agreements
if not exist "%ProgramFiles%\nodejs\node.exe" goto nodemissing
:nodepath
rem Installed but not on this window's PATH yet (it was just installed).
set "PATH=%ProgramFiles%\nodejs;%PATH%"
exit /b 0
:nodemissing
echo Node.js isn't installed - get it from https://nodejs.org and run this again.
exit /b 1
