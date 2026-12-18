@echo off
setlocal
rem Build GitDesk Qt with the Qt 6.12 MinGW kit installed in C:\Qt
set QTDIR=C:\Qt\6.12.0\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1310_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%

cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%" || exit /b 1
cmake --build "%~dp0build" || exit /b 1
windeployqt --release --no-translations --no-opengl-sw "%~dp0build\GitDeskQt.exe" || exit /b 1

echo.
echo Done: %~dp0build\GitDeskQt.exe
