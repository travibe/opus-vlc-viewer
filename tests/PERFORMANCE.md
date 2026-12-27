# Local performance checks

Run from the project folder using Windows x64, Visual Studio 2022 C++ Build Tools, the Opus SDK, 64-bit desktop VLC 3.x, FFmpeg and Python 3.12. The default SDK path matches build.cmd. Only use trusted local packages. The manifest guards against accidental substitutions. It is not proof of origin.

1. Run tools\build-performance.cmd.
2. Run python -B tests\run_performance.py build\local-baseline. Use a fresh output directory each time. To choose another pair, append --versions v1.0.0-rc.4 v1.0.0-rc.5 with the two desired release directories. Check SDK compatibility before testing future protocols.
3. Run python -B tests\compare_performance.py build\local-baseline to print the matched summary. Inspect the individual CSV files and summary.json. Keep failed runs. Report repeated outliers as well as medians, and keep raw data local.
4. Independently run tools\test-report-preview.cmd for the offline report formatter. This is separate from the timing test and the shipped viewer.

## What it measures

The runner verifies the five entries and hashes against each release manifest. It builds no production DLL. It generates silent MP4 and MKV video with a red center marker, plus 64 small MP4 files with separate paths and file identities for metadata tests. It tests A, B, B, A in separate processes to reduce order bias. The registry override is scoped to the test host. Clips and extracted packages live in a temporary directory. Repeat on a quiet system before drawing conclusions.

- Metadata runs before a pane exists. The host primes each set and requests 192 fresh output buffers per set. It validates dimensions and checks already-canceled requests. Read bytes come from process counters and include the effects of caching. These are logical I/O, not measured physical disk traffic. A timeout while opening a network file needs a separate test.
- A hidden Win32 SDK host sends the plugin its real window messages. It renders into a memory bitmap. Startup ends when the center pixel shows the generated marker. It includes the selection delay, polling and draw time. It cannot measure desktop composition, visible frame delivery or audio latency.
- Each run times 180 geometry changes in each of three states. Empty means an empty plugin pane. Layout and forced painting are recorded separately. The loop includes deliberate message-pump waits. The job's CPU time includes the host and helper, normalized to one logical core, under resize load only.
- A sibling test window holds mouse capture across 50 selections. A separate 1,000-selection burst must launch exactly one helper. This is a deliberately fast synthetic burst, not 1,000 completed playbacks. Each process then opens 24 clips, alternating normal clear and the SDK release-for-deletion message. The latter requests release without deleting a file. The timer stops at the callback return. Check immediate_exclusive_open for a value of 1 on every attempt immediately after the callback, before waiting for child exit. A second exclusive open must succeed after the wait. Older baseline runs record only the second check.
- The host captures private bytes, handle count and GDI objects before the 24 opens and after each group of six. This is a short leak screen, not a long-duration soak. All children must exit after clearing.
- Optional --metadata-only and --patterns modes of the native harness accept 128 or 576 numbered files respectively, created by the private lab scripts. No production code loads these utilities.

## Separate thumbnail pressure from metadata and playback

Use identical folders on an isolated test profile. Keep defaults as the control. Record thumbnail disk limit, actual usage, drive policy, dimensions, preload mode and thread count. Run Details view with media columns off, then on. Repeat with thumbnails on, once with the pane closed and once playing. Separate first pass, second pass and a revisit after browsing another large folder. Do not clear anyone's personal cache.

When the thumbnail store fills, compare the default capacity to a larger limit such as 1 GiB in the test profile. Keep thread count and preloading fixed. Measure revisit delay, CPU, reads, writes and worst input stalls. Larger storage may retain more previews and also retain private thumbnails longer. Restore the test profile afterwards. Never change host preferences from the plugin. Test one variable at a time.

For viewer metadata, compare fixed-size queues, two alternating banks, and least recently used eviction at equal total capacity. Test scan, revisit, backtracking, exact capacity and capacity plus one. Preserve file identity, cancellation and expiry checks. Include file replacement, parallel callers, real mixed media and memory pressure before selecting a default. Do not infer video playback speed from metadata timing.

## Fair comparison with the stock viewer

Use a separate test profile or a disposable machine. Do not enable the stock plugin or change the maintainer's configuration as part of the automated tests. Use identical media, column set, window size, display scaling, pane width, audio conditions, power plan and cache state. Record Opus, VLC, plugin and driver versions, media type, resolution and storage class. Do not record account names, paths or media titles.

1. Compare a Lister with both providers disabled, the stock provider alone and the VLC viewer alone. For each provider measure pane closed, empty, paused and playing. Compare metadata columns off and on separately. Confirm the expected provider actually served each preview.
2. Alternate run order. Separate first opens from repeat visits. Keep the same selection order and pace. Run at least three repetitions per condition, including MP3, MP4, MKV, WMV, AVI, MPEG, long GOP and high bitrate inputs. Record unsupported cases and playback errors rather than excluding them.
3. Time selection-to-highlight, selection-to-first-picture, tree and pane drags, resize, scrolling, sorting, switching folders, copy and deletion of scratch copies. Record p50, p95, worst stall and counts above 16.7, 33 and 100 ms. These are diagnostic buckets, not universal pass thresholds.
4. Measure host plus helper CPU, private bytes, read operations, dropped frames and frame intervals. Check a 30-minute soak and repeated transitions, repeat on a second PC and controlled slower storage. Verify clicks, cancellation, sharpness, aspect ratio and A/V sync. Different output resolutions must be disclosed.
5. Reject any repeatable noticeable input regression. Reproduce, isolate and fix it or leave the change out. Show limitations, hardware, matched conditions and negative findings alongside results. Do not claim superiority until actual comparisons support the specific claim.

## Standalone startup and file changes

Run `tools\build-standalone.cmd` in the project folder. The manifest enables Windows support for layered child windows used by the GPU renderer. Without it the benchmark can silently exercise Standard, so the test also checks the live renderer. Use fresh paths for these generated silent clips.

```powershell
ffmpeg -nostdin -v error -n -f lavfi -i testsrc2=size=640x360:rate=30:duration=14 -vf drawbox=x=280:y=140:w=80:h=80:color=red:t=fill -an -c:v libx264 -preset veryfast build\red.mp4
ffmpeg -nostdin -v error -n -f lavfi -i testsrc2=size=640x360:rate=30:duration=14 -vf drawbox=x=280:y=140:w=80:h=80:color=blue:t=fill -an -c:v libx264 -preset veryfast build\blue.mkv
.\build\standalone.exe dist\OpusVlcViewer.dll build\red.mp4 build\blue.mkv 0
.\build\standalone.exe dist\OpusVlcViewer.dll build\red.mp4 build\blue.mkv 2
```

The SDK host creates a hidden standalone viewer. It measures the synchronous load call, first picture signal, seek readiness, the same measurements after switching, closing, and time from closing to exclusive file access. Standard samples the rendered marker through WM_PRINTCLIENT. GPU samples VLC's displayed-picture counter, which can lag behind the actual picture. Compare versions within a mode. Neither measures visible QuickShow latency in Opus. Rows with a positive dismiss value intentionally close early and use -1 for skipped measurements.

Each run finishes with 21 loads spaced by 30 ms of message processing. Use `--burst` as the last argument for this phase alone. Record process starts and the slowest call alongside final frame time. Confirm real QuickShow sizing, focus, keyboard and mouse dismissal separately in Opus.

## Seek bar checks

Run tests/local_smoke.py with three generated clips (MP4, MKV and FLAC, each at least 20 seconds) and OPUS_VLC_TEST_BIN set to the extracted directory. Run once with OPUS_VLC_TEST_RENDERER set to 0 and again with 2. Use a separate process for each test below, setting only the listed test variables to 1. Check for "Private test desktop verified" before trusting pointer or pixel results. The child process must select its own desktop before initializing Tk. Do not discard a failed hit test without checking which window received it.

- OPUS_VLC_INTERRUPT_TEST checks cancellation, capture theft, missing button-up, Escape, focus changes, disabling, hiding, switching files and the next click.
- OPUS_VLC_SEEK_TEST with OPUS_VLC_HOVER_TEST checks timestamp accuracy, enlarged text, cursor hit testing, target selection and playback time.
- OPUS_VLC_REPAINT_TEST samples actual fill and knob pixels before and after release at three widths, paused and playing.
- OPUS_VLC_RESIZE_TEST tests 80 width changes and 240 pointer gestures per clip.
- Build tests/seek_clock.cpp with C++17 assertions enabled to check the millisecond conversion, slider round trips and stale playback samples.
