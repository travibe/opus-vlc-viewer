@echo off
setlocal
cd /d "%~dp0.."
if not defined OPUS_SDK set "OPUS_SDK=%LOCALAPPDATA%\OpusVlcViewer-build\opus"
if not defined VCToolsInstallDir call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 >nul || exit /b 1
if not exist build\reports mkdir build\reports
set opts=/nologo /O2 /std:c++17 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX
cl %opts% tests\exit_fixture.cpp /Fo:build\reports\exit.obj /Fe:build\reports\exit.exe || exit /b 1
rc /nologo /fo build\reports\settings.res settings.rc || exit /b 1
cl %opts% /I"%OPUS_SDK%\headers" tests\report_dialog.cpp metadata.cpp /Fo:build\reports\ /Fe:build\reports\dialog.exe /link build\reports\settings.res version.lib user32.lib gdi32.lib ole32.lib comctl32.lib comdlg32.lib shlwapi.lib uxtheme.lib advapi32.lib shell32.lib propsys.lib
exit /b %errorlevel%
