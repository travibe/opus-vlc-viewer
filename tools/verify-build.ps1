# Run from a clean, private checkout. This command never installs or publishes.
param([string]$InputCache)
$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot -Parent)
foreach ($folder in 'inputs','build','dist','package') {
    if (Test-Path -LiteralPath $folder) { throw "Use a fresh source directory without $folder" }
}
New-Item -ItemType Directory inputs,inputs/opus,inputs/media | Out-Null
function Get-VerifiedInput($url,$name,$digest) {
    $path = Join-Path "$pwd/inputs" $name
    if ($InputCache) {
        Copy-Item -LiteralPath (Join-Path $InputCache $name) -Destination $path
    } else {
        curl.exe --proto '=https' --proto-redir '=https' -fsSL --connect-timeout 15 --max-time 100 --retry 2 -o $path $url
        if ($LASTEXITCODE) { throw "Download failed for $name" }
    }
    if ((Get-FileHash -LiteralPath $path).Hash -ne $digest) { throw "Input mismatch for $name" }
    Write-Host "Checked $name"
}
Get-VerifiedInput 'https://cdn2.gpsoft.com.au/files/Misc/opus_sdk.zip' 'opus_sdk.zip' 'FD772C1CE1B6844D5D99B8703B995EE6BD25EC89F99694FFDC02ACF6802520BE'
Get-VerifiedInput 'https://download.videolan.org/pub/videolan/vlc/3.0.24/vlc-3.0.24.tar.xz' 'vlc-src.tar.xz' 'E7CAB503D1D7D5849B89D2CF0E1EE60D0EF6D012407791B644B9CFC0CC225FDF'
Get-VerifiedInput 'https://mediaarea.net/download/binary/libmediainfo0/26.10/MediaInfo_DLL_26.10_Windows_x64_WithoutInstaller.zip' 'MediaInfo_DLL_26.10_Windows_x64_WithoutInstaller.zip' '4EFE172DF014693732E8B64A004CF382B8599EAF86BE26A9B38C0D2993E60E1D'
Get-VerifiedInput 'https://raw.githubusercontent.com/MediaArea/MediaInfoLib/v26.10/License.html' 'MediaInfo-License.html' 'DA6D89C8E74013FA1BE6065EF6B04C7198292100EAE1C81703D6B80A3F81ABEE'
# Avoid a potential Windows tar stall on hosted runners. Use Python 3.12+ to extract
# only the reviewed inputs from the archives whose hashes were checked above.
Write-Host 'Extracting SDK headers and MediaInfo'
@'
from pathlib import Path
import tarfile, zipfile
if not hasattr(tarfile,'data_filter'):
    raise SystemExit('Python 3.12 or later is required')
base = Path('inputs')
with zipfile.ZipFile(base/'opus_sdk.zip') as sdk:
    for item in sdk.namelist():
        if item.startswith('headers/') and item.endswith('.h'):
            sdk.extract(item,base/'opus')
with tarfile.open(base/'vlc-src.tar.xz','r:xz') as vlc:
    for item in vlc:
        if item.isfile() and item.name.startswith('vlc-3.0.24/include/vlc/'):
            vlc.extract(item,base,filter='data')
with zipfile.ZipFile(base/'MediaInfo_DLL_26.10_Windows_x64_WithoutInstaller.zip') as media:
    media.extract('MediaInfo.dll',base/'media')
'@ | python -
if ($LASTEXITCODE) { throw 'Dependency extraction failed' }
Write-Host 'Verified inputs extracted. Locating Visual Studio.'
Copy-Item inputs/MediaInfo-License.html inputs/media
$env:OPUS_SDK="$pwd\inputs\opus"
$env:VLC_HEADERS="$pwd\inputs\vlc-3.0.24\include"
$env:MEDIAINFO_DIR="$pwd\inputs\media"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio C++ tools missing' }
@('@echo off', "call ""$vs\Common7\Tools\VsDevCmd.bat"" -arch=x64 -host_arch=x64 -winsdk=10.0.22621.0 || exit /b 1",
  'echo MSVC %VCToolsVersion% SDK %WindowsSDKVersion%',
  'call build.cmd || exit /b 1',
  'cl /nologo /std:c++17 /EHsc /W4 tests\seek_clock.cpp /Fo:build\clock.obj /Fe:build\clock.exe || exit /b 1',
  'build\clock.exe || exit /b 1',
  'dumpbin /exports dist\OpusVlcViewer.dll > build\exports.txt || exit /b 1') | Set-Content inputs/verify.cmd -Encoding ascii
& .\inputs\verify.cmd
if ($LASTEXITCODE) { throw 'Build or seek clock test failed' }
$exports=Get-Content build/exports.txt -Raw
foreach ($entry in 'DVP_IdentifyW','DVP_IdentifyFileW','DVP_GetFileInfoFileW','DVP_CreateViewer','DVP_Configure','DVP_ConfigureIsDialogMessageW','DVP_Uninit') {
    if ($exports -notmatch "\b$entry\b") { throw "Missing export $entry" }
}
if ($exports -match 'DVP_SetMetaData') { throw 'Unexpected metadata writer' }
& ./tools/package.ps1
