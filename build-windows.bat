@echo off
rem Builds Light Host on Windows with Visual Studio (2022 or newer) and CMake.
rem Optional: set ASIO_SDK=C:\path\to\asiosdk   and/or   set VST2_SDK=C:\path\to\vst2sdk
setlocal
cd /d "%~dp0"

where cmake >nul 2>nul || (echo [!] CMake not found. Install it from https://cmake.org/download/ & exit /b 1)
where git   >nul 2>nul || (echo [!] Git not found. Install it from https://git-scm.com/download/win & exit /b 1)

set EXTRA=
if defined ASIO_SDK set EXTRA=%EXTRA% "-DLIGHTHOST_ASIO_SDK=%ASIO_SDK%"
if defined VST2_SDK set EXTRA=%EXTRA% "-DLIGHTHOST_VST2_SDK=%VST2_SDK%"

cmake -S . -B build -A x64 %EXTRA% || exit /b 1
cmake --build build --config Release --parallel || exit /b 1

echo.
echo Done: %CD%\build\LightHost_artefacts\Release\LightHost.exe
