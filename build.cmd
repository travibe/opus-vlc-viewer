@echo off
setlocal
cd /d "%~dp0"
if not defined OPUS_SDK set "OPUS_SDK=%LOCALAPPDATA%\OpusVlcViewer-build\opus"
if not defined VLC_HEADERS set "VLC_HEADERS=%LOCALAPPDATA%\OpusVlcViewer-build\vlc-3.0.24\include"
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
if not exist build mkdir build
if not exist dist mkdir dist
set "opts=/nologo /std:c++17 /EHsc /O2 /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /guard:cf /utf-8"
cl %opts% /I"%OPUS_SDK%\headers" /LD viewer.cpp /Fo:build\viewer.obj /link user32.lib gdi32.lib ole32.lib comctl32.lib shlwapi.lib uxtheme.lib advapi32.lib /IMPLIB:build\OpusVlcViewer.lib /OUT:dist\OpusVlcViewer.dll
if errorlevel 1 exit /b 1
cl %opts% /I"%VLC_HEADERS%" player.cpp /Fo:build\player.obj /link shell32.lib user32.lib shlwapi.lib /SUBSYSTEM:WINDOWS /OUT:dist\OpusVlcPlayer.exe
exit /b %errorlevel%

