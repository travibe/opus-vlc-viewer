@echo off
setlocal
cd /d "%~dp0.."
if not defined VLC_HEADERS set "VLC_HEADERS=%LOCALAPPDATA%\OpusVlcViewer-build\vlc-3.0.24\include"
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul || exit /b 1
if not exist build mkdir build
cl /nologo /O2 /std:c++17 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I"%VLC_HEADERS%" tests\vlc_location.cpp /Fo:build\vlc_location.obj /Fe:build\vlc_location.exe shell32.lib user32.lib shlwapi.lib ole32.lib gdi32.lib xmllite.lib advapi32.lib version.lib /link /SUBSYSTEM:CONSOLE || exit /b 1
python -B tests\vlc_location.py
exit /b %errorlevel%
