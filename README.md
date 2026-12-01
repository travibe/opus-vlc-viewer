# VLC Media Viewer for Directory Opus

An independent Windows x64 viewer plugin that plays local video and audio inside the Directory Opus viewer pane using LibVLC. Playback runs in a separate process so you can keep browsing while the next clip loads.

## Install the beta

1. Install 64-bit Directory Opus 13 and the [64-bit VLC 3.x desktop player](https://www.videolan.org/vlc/download-windows.html) in its default Program Files location.
2. Download **OpusVlcViewer-0.1.0-beta.2-win-x64.zip** from the repository's Releases page and extract it.
3. Enter `/home/Viewers` in the Opus location bar. Copy both `OpusVlcViewer.dll` and `OpusVlcPlayer.exe` there.
4. In **Settings â†’ Preferences â†’ Viewer â†’ Plugins**, click **Refresh**, enable **VLC Media Viewer**, move it above **Video & Audio**, and click **OK**.
5. Open the viewer pane and select a local media file. Click the top seek bar to jump to the point you choose, or drag its thumb. Seeking while paused keeps the clip paused. The lower slider controls volume.

Upgrading from Beta 1? Close active previews, then copy both files into the same Viewers folder, replacing the older copies. If Windows says a file is in use, save your work and fully exit Opus before copying. Reopen Opus and select a clip.

To switch back, uncheck **VLC Media Viewer** and select another file. To uninstall, close any active VLC previews and remove the two files you copied. If Windows reports either file is in use, save your work and exit Opus before removing it.

## What has been tested

The first beta was tested on one PC with Opus 13.25.7 and VLC 3.0.24. MP4, MKV, FLAC, and a 4K60 10-bit HEVC sample played in the viewer pane. During rapid browsing of a folder containing many media files, Opus remained responsive while the next file loaded. There can still be a short delay before the new preview appears.

Beta 2 was checked in the Opus viewer pane for forward and backward clicks while paused. A separate playback test covered dragging, seeking during playback, and rapid file switching.

This version supports common media files on the filesystem. Playlist playback, track selection, and subtitle controls are outside its scope. The binaries are unsigned. This community project was built with OpenAI Codex and tested by an Opus user. It is independent of GPSoftware and VideoLAN.

## Roadmap

1. ~~Play local video and audio in the viewer pane while keeping Opus responsive as you browse.~~ Beta 1
2. ~~Click or drag the seek bar to jump to a point in a clip, even while paused.~~ Beta 2
3. **Up next for Beta 3 — VLC-style playback controls.** Put the seek bar and time display above a compact row with play/pause, replay, a speaker button, and volume. Keep the controls usable in a narrow Opus pane and preserve click-to-seek while paused.
4. Remember volume and mute after restarting Opus.
5. Choose whether a newly selected file plays automatically or opens paused.
6. Add keyboard shortcuts for play/pause, mute, and short jumps when the viewer has focus.
7. Show the time under the pointer on the seek bar and let users switch between elapsed and remaining time.
8. Add playback speed controls with a one-click return to normal speed.
9. Add fullscreen playback that returns to the same point in the viewer pane.

Each beta gets a rapid file-switching check. Bugs that freeze Opus or interrupt browsing take priority over the next feature.

## Feedback

Open a GitHub issue with your Opus and VLC versions, the file format and codec if known, and whether the issue occurs on selection, during playback, or when seeking.

## Build from source

Use the Visual Studio 2022 x64 C++ build tools and a Windows SDK. Download the [Directory Opus plugin SDK](https://support.gpsoft.com.au/resources) and [VLC 3.0.24 headers from the source archive](https://download.videolan.org/pub/videolan/vlc/3.0.24/). Set `OPUS_SDK` to the extracted folder containing `headers` and `VLC_HEADERS` to the VLC include folder containing `vlc`. Run `build.cmd`. The resulting DLL and EXE are in `dist`.
