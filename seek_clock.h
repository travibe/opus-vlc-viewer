#pragma once
#include <algorithm>
#include <cstdint>

// Both the hover label and VLC seek use the same millisecond target.
// Split the product so even a malformed 64-bit duration cannot overflow.
constexpr std::int64_t seekTargetMs(std::int64_t length, long position) {
    if (length <= 0 || position <= 0) return 0;
    if (position >= 1000) return length - 1;
    return (length / 1000) * position + (length % 1000) * position / 1000;
}

// Round to the nearest slider tick. Truncating twice moves the knob back
// a tick for most durations, including a seek to the last playable ms.
constexpr long seekBarPosition(std::int64_t length, std::int64_t time) {
    if (time <= 0 || length <= 0) return 0;
    if (time >= length - 1) return 1000;
    return static_cast<long>(1000.0 * time / length + 0.5);
}

// LibVLC can briefly report the pre-seek clock even after reporting the new time.
// During settling, advance only within the range reachable from the latest seek.
struct SeekClock {
    std::int64_t target = -1, displayed = 0;
    std::uint64_t issuedAt = 0;
    std::int64_t resumeSample = -1;
    unsigned resumeAdvances = 0;

    void request(std::int64_t time, std::uint64_t now) {
        target = displayed = time;
        issuedAt = now;
        resumeSample = -1;
        resumeAdvances = 0;
    }

    void resume() {
        if (target >= 0) resumeSample = displayed;
        resumeAdvances = 0;
    }

    std::int64_t sample(std::int64_t actual, std::uint64_t now, int ratePercent = 100) {
        const auto elapsed = static_cast<std::int64_t>(now - issuedAt);
        if (target >= 0) {
            // If the decoder genuinely failed to seek, eventually show its real clock.
            if (elapsed >= 4000) target = -1;
            else {
                if (actual >= target && actual <= target + elapsed * ratePercent / 100 + 250) {
                    displayed = std::max(displayed, actual);
                    if (resumeSample >= 0) resumeSample = displayed;
                    resumeAdvances = 0;
                } else if (resumeSample >= 0 && actual > displayed) {
                    // VLC can reset its time base on resume after a paused rate
                    // change. Require advancing samples, never one stale jump.
                    if (actual < resumeSample) resumeAdvances = 0;
                    if (actual > resumeSample && ++resumeAdvances >= 3) {
                        target = -1;
                        return displayed = actual;
                    }
                    resumeSample = actual;
                }
                return displayed;
            }
        }
        return displayed = actual;
    }
};
