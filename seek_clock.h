#pragma once
#include <algorithm>
#include <cstdint>

// LibVLC can briefly report the pre-seek clock even after reporting the new time.
// During settling, advance only within the range reachable from the latest seek.
struct SeekClock {
    std::int64_t target = -1, displayed = 0;
    std::uint64_t issuedAt = 0;

    void request(std::int64_t time, std::uint64_t now) {
        target = displayed = time;
        issuedAt = now;
    }

    std::int64_t sample(std::int64_t actual, std::uint64_t now, int ratePercent = 100) {
        const auto elapsed = static_cast<std::int64_t>(now - issuedAt);
        if (target >= 0) {
            // If the decoder genuinely failed to seek, eventually show its real clock.
            if (elapsed >= 4000) target = -1;
            else {
                if (actual >= target && actual <= target + elapsed * ratePercent / 100 + 250)
                    displayed = std::max(displayed, actual);
                return displayed;
            }
        }
        return displayed = actual;
    }
};
