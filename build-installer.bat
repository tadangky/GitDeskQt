@echo off
setlocal
rem Build GitDesk Qt and package it as dist\GitDeskQt-<version>-setup.exe with Inno Setup 6.

call "%~dp0build.bat" || exit /b 1

set QTDIR=C:\Qt\6.12.0\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1310_64\bin;%PATH%

set ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe
if not exist "%ISCC%" set ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe
if not exist "%ISCC%" set ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe
if not exist "%ISCC%" (
    echo Inno Setup 6 not found. Install it from https://jrsoftware.org/isdl.php
    exit /b 1
)

rem Version comes from project(GitDeskQt VERSION x.y.z ...) in CMakeLists.txt.
for /f "tokens=3" %%v in ('findstr /b /c:"project(GitDeskQt VERSION" "%~dp0CMakeLists.txt"') do set VERSION=%%v
if "%VERSION%"=="" (
    echo Could not read the version from CMakeLists.txt
    exit /b 1
)

rem Stage only what the app needs (the build folder also holds CMake/Ninja files).
set STAGE=%~dp0dist\stage
if exist "%STAGE%" rmdir /s /q "%STAGE%"
mkdir "%STAGE%" || exit /b 1
copy /y "%~dp0build\GitDeskQt.exe" "%STAGE%\" >nul || exit /b 1
windeployqt --release --no-translations --no-opengl-sw "%STAGE%\GitDeskQt.exe" || exit /b 1

"%ISCC%" /Q /DAppVersion=%VERSION% "/DStageDir=%STAGE%" "/DOutputDir=%~dp0dist" "%~dp0packaging\windows\gitdesk-qt.iss" || exit /b 1

echo.
echo Done: %~dp0dist\GitDeskQt-%VERSION%-setup.exe
