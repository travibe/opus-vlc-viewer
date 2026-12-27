#include "../seek_clock.h"
#include <cassert>

int main() {
    static_assert(seekTargetMs(20000, 140) / 1000 == 2);
    static_assert(seekTargetMs(20000, 150) / 1000 == 3);
    static_assert(seekTargetMs(20900, 480) / 1000 == 10);
    static_assert(seekTargetMs(20000, 1000) == 19999);
    static_assert(seekTargetMs(0, 1000) == 0);
    static_assert(seekTargetMs(INT64_MAX, 500) == INT64_MAX / 2);
    static_assert(seekBarPosition(0, 0) == 0);
    static_assert(seekBarPosition(20000, -1) == 0);
    static_assert(seekBarPosition(20000, 19999) == 1000);
    static_assert(seekBarPosition(100, 125) == 1000);
    for (auto length : {2001LL, 20907LL, 3599999LL, 9200711LL, 17000000000LL}) {
        for (long i = 0; i <= 1000; ++i)
            assert(seekBarPosition(length,seekTargetMs(length,i)) == i);
    }
    SeekClock clock;
    clock.request(30000, 1000);
    assert(clock.sample(30000, 1050) == 30000);
    assert(clock.sample(5000, 1250) == 30000);
    assert(clock.sample(5000, 2050) == 30000);
    assert(clock.sample(30100, 2125) == 30100);

    // Reverse direction during the same wheel gesture, then receive the old time.
    clock.request(25100, 2200);
    assert(clock.sample(25100, 2250) == 25100);
    assert(clock.sample(30100, 2450) == 25100);
    assert(clock.sample(25180, 3250) == 25180);
    assert(clock.sample(25100, 3300) == 25180);

    // A paused clock can stay exactly on target. A failed seek must recover.
    clock.request(5000, 5000);
    assert(clock.sample(5000, 8000) == 5000);
    assert(clock.sample(5000, 9100) == 5000);
    clock.request(10000, 9200);
    assert(clock.sample(5000, 9550) == 10000);
    assert(clock.sample(5400, 13200) == 5400);
    clock.request(10000, 20000);
    assert(clock.sample(12000, 21000, 200) == 12000);
    assert(clock.sample(18000, 21100, 200) == 12000);

    // A paused seek, then 2x playback. Repeated reports of one old value
    // must not move the thumb, but a new advancing clock must take over.
    clock.request(5020, 30000);
    clock.resume();
    assert(clock.sample(7404, 30450, 200) == 5020);
    assert(clock.sample(7404, 30500, 200) == 5020);
    assert(clock.sample(7404, 30550, 200) == 5020);
    assert(clock.sample(8154, 30800, 200) == 5020);
    assert(clock.sample(8904, 31200, 200) == 8904);
    clock.request(3000, 32000);
    assert(clock.sample(8904, 32100) == 3000);
    assert(clock.sample(9100, 32300) == 3000);
    assert(clock.sample(9400, 32600) == 3000);
}
