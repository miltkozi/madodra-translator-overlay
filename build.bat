@echo off
setlocal
cd /d "%~dp0"
if not exist build\tmp mkdir build\tmp
set "TEMP=%CD%\build\tmp"
set "TMP=%TEMP%"
set "VSCMD_SKIP_SENDTELEMETRY=1"
set "VSLANG=1033"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" 10.0.26100.0 || exit /b 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build build || exit /b 1
copy /y build\MadodraOverlay.exe MadodraOverlay.exe >nul || exit /b 1
echo Built %CD%\MadodraOverlay.exe
