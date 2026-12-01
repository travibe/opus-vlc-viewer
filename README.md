# VLC Media Viewer for Directory Opus

An independent Windows x64 viewer plugin that plays local video and audio inside the Directory Opus viewer pane using LibVLC. Playback runs in a separate process so you can keep browsing while the next clip loads.

## Install the beta

1. Install 64-bit Directory Opus 13 and the [64-bit VLC 3.x desktop player](https://www.videolan.org/vlc/download-windows.html) in its default Program Files location.
2. Download **OpusVlcViewer-0.1.0-beta.1-win-x64.zip** from the repository's Releases page and extract it.
3. Enter `/home/Viewers` in the Opus location bar. Copy both `OpusVlcViewer.dll` and `OpusVlcPlayer.exe` there.
4. In **Settings → Preferences → Viewer → Plugins**, click **Refresh**, enable **VLC Media Viewer**, move it above **Video & Audio**, and click **OK**.
5. Open the viewer pane and select a local media file. Drag the top slider to seek or use the lower slider for volume.

To switch back, uncheck **VLC Media Viewer** and select another file. To uninstall, close any active VLC previews and remove the two files you copied. If Windows reports either file is in use, save your work and exit Opus before removing it.

## What has been tested

The first beta was tested on one PC with Opus 13.25.7 and VLC 3.0.24. MP4, MKV, FLAC, and a 4K60 10-bit HEVC sample played in the viewer pane. During rapid browsing of a folder containing many media files, Opus remained responsive while the next file loaded. There can still be a short delay before the new preview appears.

This version supports common media files on the filesystem. Playlist playback, track selection, and subtitle controls are outside its scope. The binaries are unsigned. This community project was built with OpenAI Codex and tested by an Opus user. It is independent of GPSoftware and VideoLAN.

## Feedback

Open a GitHub issue with your Opus and VLC versions, the file format and codec if known, and whether the issue occurs on selection, during playback, or when seeking.

## Build from source

Use the Visual Studio 2022 x64 C++ build tools and a Windows SDK. Download the [Directory Opus plugin SDK](https://support.gpsoft.com.au/resources) and [VLC 3.0.24 headers from the source archive](https://download.videolan.org/pub/videolan/vlc/3.0.24/). Set `OPUS_SDK` to the extracted folder containing `headers` and `VLC_HEADERS` to the VLC include folder containing `vlc`. Run `build.cmd`. The resulting DLL and EXE are in `dist`.
