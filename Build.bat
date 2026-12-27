@echo off
rem Build the FortressGame OT6.5 gameplay update 58 with the project's MSVC x86 ABI.
rem GitHub Actions provisions MSVC x86 automatically; local builds may use VS Build Tools.
setlocal
cd /d "%~dp0"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x86" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo Install Visual Studio Build Tools with Desktop development with C++.
  exit /b 1
)
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  echo MSVC x86 tools not found. Install Desktop development with C++ and Windows SDK.
  exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
:build
where cl >nul 2>&1 || exit /b 1
if not exist out mkdir out
if not exist out\amp-build mkdir out\amp-build
if exist out\polish58-v1.built del /q out\polish58-v1.built
if exist out\amp-build\gameserver.dll del /q out\amp-build\gameserver.dll
if exist out\injector.exe del /q out\injector.exe
set CFLAGS=/nologo /std:c++17 /O2 /W3 /EHsc /MT /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX
cl %CFLAGS% /LD /Fe:out\amp-build\gameserver.dll /Fo:out\amp-build\ src\gameserver\*.cpp /link || exit /b 1
if not exist out\amp-build\gameserver.dll exit /b 1
cl %CFLAGS% /Fe:out\injector.exe /Fo:out\amp-build\ src\injector\main.cpp /link /SUBSYSTEM:CONSOLE
if errorlevel 1 exit /b 1
if not exist out\injector.exe exit /b 1
move /y out\amp-build\gameserver.dll out\gameserver.dll >nul || exit /b 1
>out\polish58-v1.built echo polish58-v1
if not exist out\polish58-v1.built exit /b 1
echo FortressGame gameplay update 58 build OK.
exit /b 0
