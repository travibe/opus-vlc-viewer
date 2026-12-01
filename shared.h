#pragma once
#include <windows.h>

// One anonymous session name per selection. Only the current user's helper opens it.
// Each control value fits in one aligned LONG; never pass pointers between processes.
enum Playback { Opening, Playing, Paused, Finished, MediaError, RuntimeError };
struct Session {
    UINT64 surface;
    wchar_t path[32768];
    volatile LONG state, position, seconds, duration, seekTo, pause, volume, mute;
    volatile LONG frames, lostFrames, audioBuffers, seekable;
};
inline LONG readValue(volatile LONG& v) { return InterlockedCompareExchange(&v, 0, 0); }
inline void setValue(volatile LONG& v, LONG n) { InterlockedExchange(&v, n); }

