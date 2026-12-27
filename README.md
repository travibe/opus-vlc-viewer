# VLC Media Viewer for Directory Opus

[![Latest stable release](https://img.shields.io/github/v/release/travibe/opus-vlc-viewer?sort=semver&label=stable&color=9b4b14)](https://github.com/travibe/opus-vlc-viewer/releases)
[![Asset downloads across all releases](https://img.shields.io/github/downloads/travibe/opus-vlc-viewer/total?label=downloads&color=27756C)](https://github.com/travibe/opus-vlc-viewer/releases)

**Play video and audio with VLC right in the Directory Opus 13 viewer pane.** You can keep selecting files while the next clip loads. You can also turn off the built-in **Video & Audio** plugin and keep media tooltips and columns, even with the viewer pane closed.

**[Download 1.0.1 for Windows x64 (ZIP)](https://github.com/travibe/opus-vlc-viewer/releases/download/v1.0.1/OpusVlcViewer-1.0.1-win-x64.zip)** · [Install](#install-or-upgrade) · [Release notes and checksum](downloads/v1.0.1.md) · [Give feedback](https://github.com/travibe/opus-vlc-viewer/discussions)

**New in 1.0.1** · QuickShow now lets Opus size the window, keeps settings and diagnostics inside the preview, and gives you a checkbox to opt out. The seek bar shows the time throughout a drag and reaches both ends. [What changed and what we tested](downloads/v1.0.1.md)

Thanks to **medp7060** for the proposed seek bar changes and testing, **mochomorocho** and **departure05** for the QuickShow reports, and **BitByte** for the earlier seek report.

[![RC6 stopped with the orange cone, dark toolbar and volume meter](docs/images/rc6-stopped.png)](docs/images/rc6-stopped.png)

Right-click Play or the picture to change viewer settings, pick audio tracks or subtitles, or review a problem report. Reports stay local until you choose to share them.

## Antivirus review update · December 18, 2026

**All three vendors have responded to the [original VirusTotal alerts](https://www.virustotal.com/gui/file/5bed3bbdccbde8d694e80e2af1aeb6cd3653e23d6be6021ac67923c909bab7e9/detection) for the RC3 playback helper (`OpusVlcPlayer.exe`).**

- **CrowdStrike, December 18** — After reviewing the submission, CrowdStrike said, “The file will no longer be detected by our scanner.” The earlier [automated analysis](https://hybrid-analysis.com/sample/5bed3bbdccbde8d694e80e2af1aeb6cd3653e23d6be6021ac67923c909bab7e9) had flagged the file.
- **Symantec (Broadcom), December 14** — Closed the review with “Detection Removed.” The SHA-256 in the response matches the RC3 helper.
- **Microsoft, December 12** — Classified the file as “Not malware” and said it removed the detection. Cloud and client checks still showed as pending when I checked that day.

The reviews above apply only to the RC3 helper. The 1.0.1 viewer and player are different, unsigned binaries. A matching SHA-256 confirms that you downloaded the published file. It does not establish that the file is safe.

The [independent RC3 rebuild on GitHub](https://github.com/travibe/opus-vlc-viewer/actions/runs/48984973561) matched the published helper’s machine code and data after accounting for compiler records and timestamps.

[The GitHub Windows build of RC4](https://github.com/travibe/opus-vlc-viewer/actions/runs/48992797416) passed the dependency, plugin export, seek clock and packaging checks. The release ZIP was built locally. Use the published checksum to verify your download.

If you get a warning, leave protection enabled and hold off on running the file. Please [report the version, filename, SHA-256 and detection name](https://github.com/travibe/opus-vlc-viewer/issues/new) without sharing personal paths. [Check the 1.0.1 ZIP checksum](downloads/v1.0.1.md#download-verification).

[![RC3 playing a sunset video at 0:20 of 0:48, with the seek bar and playback controls below](docs/images/video.png)](docs/images/video.png)

*The RC3 viewer pane in the Directory Opus SDK test host. All playback examples on this page use generated media.*

## Why I made this

I wanted to be able to go through a folder full of videos without having to wait on the player every time I clicked another file. I don't mind if it takes a second for the picture to come up. I just want to keep working in the meantime.

This plugin runs LibVLC in a separate process. I used **OpenAI Codex** to write the code and help with the documentation. I chose the features and tested the plugin on my own PC. This is a free, independent community project, unaffiliated with GPSoftware, VideoLAN or MediaArea.

## Install or upgrade

You need **64-bit Directory Opus 13** and the [64-bit VLC 3.x desktop player](https://www.videolan.org/vlc/download-windows.html). Use a trusted machine-wide VLC installation in a protected folder. The helper checks the registered install directory, App Paths and uninstall location on fixed local drives, then the standard Program Files folder. It skips network paths and junctions. Portable and per-user installs are outside that search. The plugin and helper are unsigned.

1. [Download the 1.0.1 ZIP](https://github.com/travibe/opus-vlc-viewer/releases/download/v1.0.1/OpusVlcViewer-1.0.1-win-x64.zip) and extract it. In Opus, enter `/home/Viewers` in the location bar to find the installation folder.
2. Finish any file operations and fully exit Opus. In File Explorer, open that folder. By default it's `C:\Program Files\GPSoftware\Directory Opus\Viewers`. If upgrading, back up both existing plugin files and the entire OpusVlc folder outside Viewers.
3. Copy **`OpusVlcViewer.dll`**, **`OpusVlcPlayer.exe`** and the **entire `OpusVlc` folder** there. Replace the older plugin files if upgrading. The new folder contains MediaInfo and its license.
4. Start Opus. Open **Settings → Preferences → Viewer → Plugins**. Enable **VLC Media Viewer** and move it above **Video & Audio**. You can disable **Video & Audio**. Leave the separate audio-tag and thumbnail providers enabled.
5. Open the viewer pane and select a local video or music file. Right-click Play or the picture and choose **Viewer settings**. You can also select **VLC Media Viewer** in the same preferences panel and click **Configure**.

**To switch back**, re-enable **Video & Audio** and uncheck **VLC Media Viewer**. To roll back, fully exit Opus and restore both plugin files and the OpusVlc folder together. To uninstall, move those three items outside Viewers while Opus is closed.

## QuickShow

Select a video and use your Opus QuickShow key, usually **Space**. Opus controls the maximum window size. The player reports the video dimensions once VLC reads them.

- Press **M** to mute, **E** to step one frame, or **F** to maximize and restore the preview.
- For **Left** and **Right** to include videos, enable **Preferences → Viewer → Standalone Viewer → QuickShow → Add all files to next/previous list**. That includes other file types too.
- Open **Viewer settings** or **Report a problem** without leaving the preview. **Escape** backs out one level. Clicking outside can still close the preview and discard a draft. In QuickShow, Save as takes a full path to a new local text file.
- To opt out, uncheck **Viewer settings → Playback → Use in QuickShow**. This applies to the next file. Opus picks the fallback, so some formats may have no preview. The regular viewer pane, tooltips and columns stay available. You can turn it back on from the pane or **Configure**.

The plugin uses the window layout to recognize QuickShow. Custom layouts may behave differently. For keyboard shortcuts it filters messages on the active standalone viewer thread only, with no global keyboard hook or input logging.

## Try it in a folder

[![RC6 playing generated test bars with an A–B segment selected in orange](docs/images/rc6-loop.png)](docs/images/rc6-loop.png)

Click **A–B** at the start of a section, then again at the end. The two orange marks show what will repeat. Click a third time to clear the loop. Right-clicking the button clears either mark. If paused, press Play to hear or see the loop. The next file starts with no marks.

The older examples below show file switching and the audio spectrum.

| Switch between files | Preview music |
| --- | --- |
| [![Animated capture of the plugin playing two video samples and an audio sample in turn](docs/images/preview.gif)](docs/images/preview.gif) | [![Live spectrum bars generated by VLC from a FLAC test signal](docs/images/spectrum.png)](docs/images/spectrum.png) |
| Two MP4 clips followed by a FLAC. The loop combines short playback excerpts from the SDK host. | Click the spectrum to pause. If you prefer cover art, enable it in **Configure**. |

| What you want to do | Default controls |
| --- | --- |
| Play or pause | Click the picture or spectrum, or press **Space**. |
| Find a scene | Click or drag the seek bar, even while paused. Hover or hold the knob to see the time. |
| Skip ahead or back | Roll the wheel over the picture or seek bar, or press **←** / **→**. The default jump is five seconds. |
| Go through a folder | Use **Previous**, **Stop** or **Next**. The repeat button cycles through off, folder and one file. |
| Change speed | Click **1×** to choose a speed from 0.5× to 2×. Click the new speed to reset it. |
| Mute or go fullscreen | Press **M** to mute or **F** for fullscreen. **Esc** returns to the same playback session. |
| Switch audio or subtitles | Right-click Play or the picture and choose a numbered track. Place a matching SRT beside the video before opening it for external subtitles. |
| Advance one frame | Press **E** to pause and step forward. |
| Read the clocks | Elapsed time is on the left. Click either clock to switch the right side between remaining time and duration. |
| Check a playback problem | Right-click Play or the picture and choose **Report a problem / playback diagnostics**. Edit, copy, save or discard the text. |
| Recover after the player exits unexpectedly | If **Retry** appears, review the report before retrying or switching files. GPU playback can first retry on Standard. |

These controls apply to the focused viewer pane. [QuickShow](#quickshow) uses its own shortcuts.

### Choose a video renderer

One ZIP includes all three modes. Go to **Settings → Preferences → Viewer → Plugins → VLC Media Viewer → Configure → Video renderer**. You can also right-click the picture or Play and choose **Video renderer (saved)**. The choice is saved for your Windows user. A change made from the pane reloads the current video and clears any A–B marks. Other panes use the new preference on their next load.

| Mode | How it works |
| --- | --- |
| **Standard** (default) | Uses software playback. The preview is capped at 960 × 540, including fullscreen. |
| **Automatic** (experimental) | Tries Direct3D 11 for MP4, MKV, MOV and WebM on local fixed drives outside Remote Desktop. Returns to Standard if VLC's D3D11VA module isn't loaded after the first few frames. |
| **Hardware Accelerated** (experimental) | Prefers Direct3D 11 for those formats plus AVI, WMV, MPG and MPEG on drive-letter paths. VLC can still decode in software. |

The GPU path uses DirectComposition and resizes the video buffer after a drag settles. It fits portrait video to narrow panes and caps the buffer at 1920 × 1080. Audio, other video types and UNC paths use Standard. Actual hardware decoding depends on VLC, the codec and your graphics driver.

On detected startup, presentation or no-frame failures, the viewer tries Standard once. It tries to preserve the position on seekable files. It never captures your screen to detect black frames. If the timer moves but the picture stays black, select **Standard** and check **Report a problem / playback diagnostics**. The report shows your preference and the playback path used.

### Make the mouse work your way

[![RC3 settings showing autoplay, album art, click actions and wheel seek interval](docs/images/settings.png)](docs/images/settings.png)

Assign single-click, double-click and middle-click separately. The wheel can seek in either direction, adjust volume or do nothing. Choose a seek step of 1, 2, 5, 10, 15, 30 or 60 seconds.

Right-click **Play/Pause** to turn autoplay on or off. The viewer remembers this setting, volume and mute. Right-click **Repeat** to restart the current file.

## Tooltips and columns with the pane closed

Looking for a movie with a Spanish audio track? In **Details** view, right-click a column header and look under **Movies** for audio languages. Under **Music**, try artist, album, track number or bitrate. Opus can use these fields in info tips, tiles and filters too.

[![Sample data returned by Opus for MP4, MP3, MKV and FLAC, including English and Spanish audio tracks in the MP4](docs/images/metadata.png)](docs/images/metadata.png)

*Test results from four generated files, laid out here for comparison. Your Opus columns and info tips depend on your layout, the file, its tags and the active providers.*

The viewer uses MediaInfo to read local file details without starting playback. Metadata access is read-only. Opus and other providers handle edits. Test edits on copies, especially video titles and MP4 comments. Thumbnails and certain specialized columns come from Windows or other Opus providers. [See the available fields in RC3](downloads/v1.0.0-rc.3.md).

## File types and testing

The viewer recognizes **38 extensions**, including all 29 in the stock configuration tested here. Playback depends on the codecs available in VLC.

<details>
<summary>Show all 38 extensions and format limitations</summary>

3GP, AAC, AIFF, ASF, ASX, AVI, DIV, DIVX, DVR-MS, FLAC, FLV, M1V, M2TS, M2V, M4A, M4V, MKV, MLV, MOV, MP2V, MP3, MP4, MPA, MPE, MPEG, MPG, MPV2, OGG, OGV, OPUS, TS, VOB, WAV, WEBM, WM, WMA, WMV and WTV.

XML ASX playlists can open local media entries with relative paths. Web links, nested playlists, parent traversal and paths through junctions are skipped. WTV technical details were limited in testing. DVR-MS and MLV playback still need verification.

</details>

## Feedback and problem reports

If you run into trouble, right-click Play or the picture and choose **Report a problem / playback diagnostics**. Tell me which file type you tried, how to repeat the problem and what happened.

Reports stay local. The automatic fields cover versions, file type, player state, timing, playback settings and counters. They omit filenames, paths, titles, account and device names, raw errors and memory dumps. Review any details you add. Save creates a new UTF-8 text file. Clipboard history, synchronization and saved files can retain copies. Discard closes the draft. **Open GitHub** asks first and opens a public issue form without attaching your text. GitHub receives a page visit. Paste only what you want public under your account.

If a seek misses, please include whether the file was paused, the time you clicked and where playback landed. **Bar releases** counts completed pointer gestures. **Seek requests** includes other controls and can combine rapid clicks. [Intermittent seeking](https://github.com/travibe/opus-vlc-viewer/issues/1) and [Preferences and dragging](https://github.com/travibe/opus-vlc-viewer/issues/2) have separate threads.

- [Share feedback, ask a question or suggest a feature](https://github.com/travibe/opus-vlc-viewer/discussions).
- [Report a bug](https://github.com/travibe/opus-vlc-viewer/issues/new). Include your Opus and VLC versions, file type, codec if known, and what you were doing. Please leave private paths and personal media out of public reports.

<details>
<summary>Test history from RC6 back through the betas</summary>

[RC6 tests and limits](downloads/v1.0.0-rc.6.md#testing-and-limits) cover loop playback, preferences, recovery, alternate VLC locations and browsing performance.

RC5 passed 36 playback clock checks across MP3, MP4, MKV, AVI, WMV and FLAC in a Windows SDK host. [Test details and limits](downloads/v1.0.0-rc.5.md#testing-and-limits).

RC4 passed nine live seeks across MP3, MP4 and MKV in Directory Opus 13.25.8 with VLC 3.0.24. A damaged MP4 stopped during repeat and the next MP3 played. The SDK host tests covered audio selection, rendered embedded and external captions, frame stepping and rapid switching.

RC3 was checked on one PC with Directory Opus 13.25.8. With Video & Audio disabled, the MP4, MKV and MP3 hover tips and the Details columns displayed media information. An MP4 played in the viewer pane. SDK checks covered 38 extension registrations, cancellation, two audio languages, tagged music, a title edit on an MP4 copy, album artwork, playback controls and rapid selection. Comprehensive codec and file-variant testing remains open.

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

</details>

## Roadmap

Next up are everyday browsing performance, slower storage, language labels for tracks and testing on more display setups. Please keep reporting delays when selecting files, resizing the pane or moving files after playback.

<details>
<summary>Completed features by release</summary>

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
11. ~~Click to pause and show a live spectrum for music.~~ 1.0 RC2
12. ~~Add media tooltips, columns, configurable mouse controls and optional album art.~~ 1.0 RC3
13. ~~Add audio track selection, captions, single-frame advance and local diagnostics.~~ 1.0 RC4
14. ~~Improve seek handling, repeat recovery and repeated metadata reads.~~ 1.0 RC4
15. ~~Use the mouse release point for seeking and prevent a stale refresh from moving the slider back.~~ 1.0 RC5. [Awaiting feedback](https://github.com/travibe/opus-vlc-viewer/issues/1).
16. ~~Add editable reports, manual retry, viewer settings during playback and registered custom VLC folders.~~ 1.0 RC6
17. ~~Add the dark transport controls, separate clocks, volume meter, stopped cone and A–B loops.~~ 1.0 RC6
18. ~~Ship Standard, Automatic and Hardware Accelerated playback in one package with a saved preference and fallback.~~ 1.0 RC6
19. ~~Improve Preferences reopening, dragging, repeated seeks, hover timing and volume adjustment.~~ 1.0.0
20. ~~Add QuickShow sizing, shortcuts, in-window dialogs and an opt-out. Keep the timestamp visible while dragging and improve interrupted seeks.~~ 1.0.1

</details>

Each release gets a rapid file-switching check. Bugs that freeze Opus or interrupt browsing take priority over the next feature.

## Build from source

Use the Visual Studio 2022 x64 C++ build tools and a Windows SDK. Download the [Directory Opus plugin SDK](https://support.gpsoft.com.au/resources) and [VLC 3.0.24 headers from the source archive](https://download.videolan.org/pub/videolan/vlc/3.0.24/). Set `OPUS_SDK` to the extracted folder containing `headers` and `VLC_HEADERS` to the VLC include folder containing `vlc`.

Extract the signed `MediaInfo.dll` from [MediaInfo 26.10 for Windows x64](https://mediaarea.net/download/binary/libmediainfo0/26.10/MediaInfo_DLL_26.10_Windows_x64_WithoutInstaller.zip). Save the [library license](https://raw.githubusercontent.com/MediaArea/MediaInfoLib/v26.10/License.html) as `MediaInfo-License.html` beside it. Set `MEDIAINFO_DIR` to their folder. Run `build.cmd` and use the files and subfolder in `dist`.

For a fresh build with verified inputs, run **tools/verify-build.ps1** in PowerShell 7 with Python 3.12 or later, the Visual Studio 2022 C++ tools and Windows SDK 10.0.22621.0 installed. It checks dependency hashes, builds both binaries, verifies exports, tests the seek clock and creates a ZIP with SHA-256 checksums.
