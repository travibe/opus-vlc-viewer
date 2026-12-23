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
