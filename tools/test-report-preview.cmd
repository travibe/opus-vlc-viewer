@echo off
setlocal
cd /d "%~dp0.."
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul || exit /b 1
if not exist build mkdir build
cl /nologo /O2 /std:c++17 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX tests\report_preview.cpp /Fo:build\report_preview.obj /Fe:build\report_preview.exe shlwapi.lib || exit /b 1
build\report_preview.exe
exit /b %errorlevel%
