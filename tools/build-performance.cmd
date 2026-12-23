@echo off
setlocal
cd /d "%~dp0.."
if not defined OPUS_SDK set "OPUS_SDK=%LOCALAPPDATA%\OpusVlcViewer-build\opus"
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul || exit /b 1
if not exist build mkdir build
cl /nologo /O2 /std:c++17 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I"%OPUS_SDK%\headers" tests\performance.cpp /Fo:build\performance.obj /Fe:build\performance.exe ole32.lib advapi32.lib gdi32.lib user32.lib psapi.lib
exit /b %errorlevel%
