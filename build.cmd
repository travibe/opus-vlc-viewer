@echo off
setlocal
cd /d "%~dp0"
if not defined OPUS_SDK set "OPUS_SDK=%LOCALAPPDATA%\OpusVlcViewer-build\opus"
if not defined VLC_HEADERS set "VLC_HEADERS=%LOCALAPPDATA%\OpusVlcViewer-build\vlc-3.0.24\include"
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
if defined VSCMD_ARG_TGT_ARCH if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
    echo Run build.cmd in an x64 Developer Command Prompt.
    exit /b 1
)
if not exist build mkdir build
if not exist dist mkdir dist
set "opts=/nologo /std:c++17 /EHsc /O2 /W4 /MT /DUNICODE /D_UNICODE /DNOMINMAX /guard:cf /utf-8"
if not defined MEDIAINFO_DIR set "MEDIAINFO_DIR=%LOCALAPPDATA%\OpusVlcViewer-build"
if not exist dist\OpusVlc mkdir dist\OpusVlc
copy /y "%MEDIAINFO_DIR%\MediaInfo.dll" dist\OpusVlc\ >nul || exit /b 1
copy /y "%MEDIAINFO_DIR%\MediaInfo-License.html" dist\OpusVlc\ >nul || exit /b 1
rc /nologo /d PLAYER /fo build\player.res version.rc || exit /b 1
rc /nologo /fo build\settings.res settings.rc || exit /b 1
cl %opts% /I"%OPUS_SDK%\headers" /LD viewer.cpp metadata.cpp /Fo:build\ /link /MACHINE:X64 build\settings.res version.lib user32.lib gdi32.lib ole32.lib comctl32.lib comdlg32.lib shlwapi.lib uxtheme.lib advapi32.lib shell32.lib propsys.lib /IMPLIB:build\OpusVlcViewer.lib /OUT:dist\OpusVlcViewer.dll
if errorlevel 1 exit /b 1
cl %opts% /I"%VLC_HEADERS%" player.cpp /Fo:build\player.obj /link /MACHINE:X64 build\player.res shell32.lib user32.lib shlwapi.lib ole32.lib gdi32.lib xmllite.lib advapi32.lib version.lib /SUBSYSTEM:WINDOWS /OUT:dist\OpusVlcPlayer.exe
exit /b %errorlevel%

