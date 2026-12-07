#include "../seek_clock.h"
#include <cassert>

int main() {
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
}
