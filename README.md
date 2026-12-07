# VLC Media Viewer for Directory Opus

An independent Windows x64 viewer plugin that plays local video and audio inside the Directory Opus viewer pane using LibVLC. Playback runs in a separate process so you can keep browsing while the next clip loads.

[1.0 RC2 release notes](downloads/v1.0.0-rc.2.md)

## Install the release candidate

1. Install 64-bit Directory Opus 13 and the [64-bit VLC 3.x desktop player](https://www.videolan.org/vlc/download-windows.html) in its default Program Files location.
2. Download the [1.0 RC2 Windows x64 ZIP](https://github.com/travibe/opus-vlc-viewer/releases/download/v1.0.0-rc.2/OpusVlcViewer-1.0.0-rc.2-win-x64.zip) and extract it.
3. Enter `/home/Viewers` in the Opus location bar. Copy both `OpusVlcViewer.dll` and `OpusVlcPlayer.exe` there.
4. In **Settings > Preferences > Viewer > Plugins**, click **Refresh**, enable **VLC Media Viewer**, move it above **Video & Audio**, and click **OK**.
5. Open the viewer pane and select a local media file. Click the top seek bar to jump to the point you choose, or drag its thumb. Seeking while paused keeps the clip paused. The lower row has previous file, play/pause, stop, next file, repeat, mute, and volume controls. Hover over a button to see its function.

Upgrading from an earlier beta? Close active previews, then copy both files into the same Viewers folder, replacing the older copies. If Windows says a file is in use, save your work and fully exit Opus before copying. Reopen Opus and select a clip.

To switch back, uncheck **VLC Media Viewer** and select another file. To uninstall, close any active VLC previews and remove the two files you copied. If Windows reports either file is in use, save your work and exit Opus before removing it.

Hover over the picture or seek bar and roll up to jump forward five seconds per notch, or down to go back. Right-click Play/Pause and uncheck “Autoplay newly selected files” to open the next file paused. Check it again to restore autoplay. The viewer remembers this choice, volume and mute for your Windows user.

Stop (■), immediately to the right of Play/Pause, ends playback. Press Play to start the same file from the beginning. The repeat arrows cycle through Off, Repeat folder (highlighted), and Repeat one (highlighted with a 1). Repeat folder plays supported media in filename order inside the preview and wraps to the first file. Repeat one loops the current file until you stop it or turn repeat off. Right-click the repeat arrows for Replay from start.

Click the video picture or the music spectrum once to pause, and click again to resume. Music files show frequency bars driven by the playing audio. Low frequencies appear on the left and high frequencies on the right. Space plays or pauses, M mutes or unmutes, and the left and right arrows seek five seconds. F toggles fullscreen and Esc returns to the pane. The fullscreen button works with the mouse and keeps the same playback session and controls. Fullscreen enlarges the performance-oriented preview (up to 960 × 540).

Hover over the seek bar to see the time at the pointer. Click the clock to switch between elapsed and remaining time. The viewer remembers that choice. Click 1× to choose 0.5×, 0.75×, 1×, 1.25×, 1.5× or 2×. At another speed, click the speed button once to return to 1×. Right-click it at any speed to open the menu.

## What has been tested

RC2 was tested with generated audio and video in the Opus SDK host on one Windows PC. The picture and the audio display both paused and resumed on click. Rendered bars shifted from bass to treble and fell during silence. An MP3 with embedded artwork also displayed the changing spectrum. The existing playback, fullscreen, rapid-selection and helper-cleanup tests passed.

In the installed Directory Opus 13.25.7 viewer pane with VLC 3.0.24, seven generated legacy samples passed. AVI covered Xvid-tagged MPEG-4 Part 2 with MP3 audio and Microsoft MPEG-4 v2 with PCM audio. MPG covered MPEG-1 with MP2 audio and MPEG-2 with AC-3 audio. WMV covered Windows Media Video 7, 8 and 9 (Main Profile). Each file produced decoded pictures and played audio buffers, paused and resumed by clicking the picture, and accepted forward and backward seeks.

RC1 checks follow.

Tested on one Windows PC with Directory Opus 13.25.7 and VLC 3.0.24. In the installed viewer, a drag selected three files while an MP4 played. After switching to an MKV, Space paused playback at 0:12, F opened fullscreen, and Esc returned to the same paused frame and time.

A fresh extraction of the release ZIP passed the SDK-host tests for focus-scoped shortcuts, hover and remaining time, six speed settings, measured 2× playback, fullscreen while playing and paused, and closing the viewer during fullscreen audio. The tests also covered repeat, damaged-file recovery, 30 rapid file selections, saved preferences and helper shutdown. Testing on another PC is the remaining compatibility check.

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
7. ~~Add keyboard shortcuts for play/pause, mute, and short jumps when the viewer has focus.~~ 1.0 RC1
8. ~~Show the time under the pointer on the seek bar and let users switch between elapsed and remaining time.~~ 1.0 RC1
9. ~~Add playback speed controls with a one-click return to normal speed.~~ 1.0 RC1
10. ~~Add fullscreen playback that returns to the same point in the viewer pane.~~ 1.0 RC1

Each beta gets a rapid file-switching check. Bugs that freeze Opus or interrupt browsing take priority over the next feature.

## Feedback

Open a GitHub issue with your Opus and VLC versions, the file format and codec if known, and whether the issue occurs on selection, during playback, or when seeking.

## Build from source

Use the Visual Studio 2022 x64 C++ build tools and a Windows SDK. Download the [Directory Opus plugin SDK](https://support.gpsoft.com.au/resources) and [VLC 3.0.24 headers from the source archive](https://download.videolan.org/pub/videolan/vlc/3.0.24/). Set `OPUS_SDK` to the extracted folder containing `headers` and `VLC_HEADERS` to the VLC include folder containing `vlc`. Run `build.cmd`. The resulting DLL and EXE are in `dist`.
