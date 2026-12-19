#include <assert.h>
#include "xh_barge_duck.h"

int main(void) {
    xh_duck_t d = {0};
    int16_t full[] = {-32768, -32768};
    assert(xh_duck_power(full, 2) == 1073741824u);
    assert(!xh_duck_power(NULL, 0));
    // Playback-only residual, and speech when the speaker is quiet.
    for (int i = 0; i < 10; ++i)
        assert(!xh_duck_update(&d, 32000 * i, true, 40000, true, 1000));
    assert(!xh_duck_update(&d, 500000, true, 0, true, 9000));
    // A single spike is not enough, two near-end frames lower the speaker.
    assert(!xh_duck_update(&d, 600000, true, 40000, true, 9000));
    assert(!xh_duck_update(&d, 632000, true, 40000, true, 500));
    assert(!xh_duck_update(&d, 664000, true, 40000, true, 7000));
    assert(xh_duck_update(&d, 696000, true, 40000, true, 7000));
    assert(xh_duck_update(&d, 1400000, true, 0, false, 0));
    assert(!xh_duck_update(&d, 1600000, true, 0, true, 500));
    // A previous reply / disabled setting cannot keep the speaker ducked.
    assert(!xh_duck_update(&d, 1700000, true, 40000, true, 12000));
    assert(xh_duck_update(&d, 1732000, true, 40000, true, 12000));
    assert(!xh_duck_update(&d, 1733000, false, 40000, true, 10000));
    assert(!xh_duck_update(&d, 1734000, true, 40000, true, 12000));
    return 0;
}
