#pragma once
#include <windows.h>

// One anonymous session name per selection. Only the current user's helper opens it.
// Each control value fits in one aligned LONG; never pass pointers between processes.
enum Playback { Opening, Playing, Paused, Finished, MediaError, RuntimeError };
enum RepeatMode { RepeatOff, RepeatFolder, RepeatOne };
constexpr int TrackLimit = 32;
struct TrackList {
    volatile LONG count, active, request; // request = slot+1, zero means idle.
    volatile LONG ids[TrackLimit];
};
struct Session {
    UINT64 surface;
    wchar_t path[32768];
    volatile LONG state, position, seconds, duration, seekTo, pause, volume, mute;
    volatile LONG frames, lostFrames, audioBuffers, seekable;
    volatile LONG wheelSeconds, repeatMode;
    wchar_t nextPath[32768]; // Published by the helper before setting Finished.
    volatile LONG ratePercent, appliedRate; // RC1 extension, negotiated at helper startup.
    // Only access extensions negotiated at helper startup.
    volatile LONG vlcVersion, rawSeconds, lastSeekSeconds, seekCount, step;
    TrackList audioTracks, subtitles;
    volatile LONG displayAspect, directInput; // Aspect is in millionths.
    // RC6 only. The pane requests a mark or reset, the helper owns both points.
    volatile LONG abCommand, abStart, abEnd, abLength, abWraps;
    volatile LONG autoMode, needStandard, primeStill;
    // Only the standalone-v1 protocol publishes this packed display size.
    volatile LONG displaySize;
};
inline LONG readValue(volatile LONG& v) { return InterlockedCompareExchange(&v, 0, 0); }
inline void setValue(volatile LONG& v, LONG n) { InterlockedExchange(&v, n); }

constexpr unsigned PreviewWidth = 960, PreviewHeight = 540;
constexpr unsigned PreviewBytes = PreviewWidth * ((PreviewHeight + 31) & ~31u) * 4;
struct PreviewFrame {
    volatile LONG busy;
    unsigned width, height, pitch;
    DWORD padding[4]; // VLC requires the start of each plane to be 32-byte aligned.
    alignas(32) BYTE pixels[PreviewBytes];
};
struct PreviewFrames {
    volatile LONG latest; // One-based index; zero until the first complete frame.
    // 0 until the track is inspected, -1 when only the picture dimensions are known.
    volatile LONG displayAspectMillionths;
    DWORD padding[6];
    PreviewFrame slots[3];
};

