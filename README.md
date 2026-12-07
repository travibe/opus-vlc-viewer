# VLC Media Viewer for Directory Opus

An independent Windows x64 viewer plugin that plays local video and audio inside the Directory Opus viewer pane using LibVLC. Playback runs in a separate process so you can keep browsing while the next clip loads.

[Beta 5 release notes](downloads/v0.1.0-beta.5.md)

## Install the beta

1. Install 64-bit Directory Opus 13 and the [64-bit VLC 3.x desktop player](https://www.videolan.org/vlc/download-windows.html) in its default Program Files location.
2. Download the [Beta 5 Windows x64 ZIP](https://github.com/travibe/opus-vlc-viewer/releases/download/v0.1.0-beta.5/OpusVlcViewer-0.1.0-beta.5-win-x64.zip) and extract it.
3. Enter `/home/Viewers` in the Opus location bar. Copy both `OpusVlcViewer.dll` and `OpusVlcPlayer.exe` there.
4. In **Settings > Preferences > Viewer > Plugins**, click **Refresh**, enable **VLC Media Viewer**, move it above **Video & Audio**, and click **OK**.
5. Open the viewer pane and select a local media file. Click the top seek bar to jump to the point you choose, or drag its thumb. Seeking while paused keeps the clip paused. The lower row has previous file, play/pause, stop, next file, repeat, mute, and volume controls. Hover over a button to see its function.

Upgrading from an earlier beta? Close active previews, then copy both files into the same Viewers folder, replacing the older copies. If Windows says a file is in use, save your work and fully exit Opus before copying. Reopen Opus and select a clip.

To switch back, uncheck **VLC Media Viewer** and select another file. To uninstall, close any active VLC previews and remove the two files you copied. If Windows reports either file is in use, save your work and exit Opus before removing it.

Hover over the picture or seek bar and roll up to jump forward five seconds per notch, or down to go back. Right-click Play/Pause and uncheck “Autoplay newly selected files” to open the next file paused. Check it again to restore autoplay. The viewer remembers this choice, volume and mute for your Windows user.

Stop (■), immediately to the right of Play/Pause, ends playback. Press Play to start the same file from the beginning. The repeat arrows cycle through Off, Repeat folder (highlighted), and Repeat one (highlighted with a 1). Repeat folder plays supported media in filename order inside the preview and wraps to the first file. Repeat one loops the current file until you stop it or turn repeat off. Right-click the repeat arrows for Replay from start.

## What has been tested

Beta 5 was checked in an SDK host with a fresh process for preference persistence. Also verified five-second forward and backward wheel jumps and the Play/Pause context menu in the installed Directory Opus viewer pane.

Beta 4 prioritizes file selection during video playback. It renders a pane-sized preview up to 960 × 540 pixels and waits until you release a file selection before opening the next clip. The picture follows the video track's display aspect ratio and rotation, including widescreen footage stored with non-square pixels.

On one Windows PC, an Opus user reported smoother drag-selection with video playing. A generated 60 fps clip produced about 60 preview paints per second in a separate viewer-host test. Image bounds were checked at two pane widths with square-pixel, anamorphic widescreen, 4:3, and rotated portrait clips.

The first beta was tested on one PC with Opus 13.25.7 and VLC 3.0.24. MP4, MKV, FLAC, and a 4K60 10-bit HEVC sample played in the viewer pane. During rapid browsing of a folder containing many media files, Opus remained responsive while the next file loaded. There can still be a short delay before the new preview appears.

Beta 2 was checked in the Opus viewer pane for forward and backward clicks while paused. A separate playback test covered dragging, seeking during playback, and rapid file switching.

The Beta 3 toolbar was tested with VLC 3.0.24 in a Windows SDK viewer host at pane widths of 220 and 680 pixels. Checks covered replay from pause and end of file, seeking while paused or playing, volume and mute, and 30 rapid file selections.

On one PC running Directory Opus 13.25.7, the installed Beta 3 viewer opened an MP3 and displayed Previous file, Play/Pause, Next file, Replay, and Mute.

This version supports common media files on the filesystem. Playlist playback, track selection, and subtitle controls are outside its scope. The binaries are unsigned. This community project was built with OpenAI Codex and tested by an Opus user. It is independent of GPSoftware and VideoLAN.

## Roadmap

1. ~~Play local video and audio in the viewer pane while keeping Opus responsive as you browse.~~ Beta 1
2. ~~Click or drag the seek bar to jump to a point in a clip, even while paused.~~ Beta 2
3. ~~Add VLC-style playback controls with Previous and Next file buttons.~~ Beta 3
4. ~~Improve file selection during playback and preserve video display proportions.~~ Beta 4
5. ~~Remember volume and mute after restarting Opus.~~ Beta 5 also adds mouse-wheel seeking, Stop, and repeat modes.
6. ~~Choose whether a newly selected file plays automatically or opens paused.~~ Beta 5
7. **Up next** — Add keyboard shortcuts for play/pause, mute, and short jumps when the viewer has focus.
8. Show the time under the pointer on the seek bar and let users switch between elapsed and remaining time.
9. Add playback speed controls with a one-click return to normal speed.
10. Add fullscreen playback that returns to the same point in the viewer pane.

Each beta gets a rapid file-switching check. Bugs that freeze Opus or interrupt browsing take priority over the next feature.

## Feedback

Open a GitHub issue with your Opus and VLC versions, the file format and codec if known, and whether the issue occurs on selection, during playback, or when seeking.

## Build from source

Use the Visual Studio 2022 x64 C++ build tools and a Windows SDK. Download the [Directory Opus plugin SDK](https://support.gpsoft.com.au/resources) and [VLC 3.0.24 headers from the source archive](https://download.videolan.org/pub/videolan/vlc/3.0.24/). Set `OPUS_SDK` to the extracted folder containing `headers` and `VLC_HEADERS` to the VLC include folder containing `vlc`. Run `build.cmd`. The resulting DLL and EXE are in `dist`.
