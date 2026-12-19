#include "xh_echo_diag.h"
#include <assert.h>

enum { N = 4096, PAD = 1024 };

static void trial(int ms, int polarity, bool with_noise) {
    static int16_t source[N + 2 * PAD], mic[N];
    uint32_t seed = 287;
    for (int i = 0; i < N + 2 * PAD; ++i) {
        seed = seed * 1664525u + 1013904223u;
        source[i] = (int16_t)((int)(seed >> 20) - 2048) * 8;
    }
    for (int i = 0; i < N; ++i) {
        seed = seed * 1664525u + 1013904223u;
        const int noise = with_noise ? ((int)(seed >> 20) - 2048) * 3 : 0;
        mic[i] = 776 + polarity * source[PAD + i - 16 * ms] / 2 + noise;
    }
    xh_echo_diag_t d = {0};
    xh_echo_result_t r;
    /* Non-aligned chunks and multiple ring wraps. */
    for (unsigned i = 0; i < N; i += 173)
        xh_echo_diag_feed(&d, mic + i, source + PAD + i, N - i < 173 ? N - i : 173);
    assert(xh_echo_diag_estimate(&d, &r));
    assert(r.lag_ms == ms && r.polarity == polarity && r.strength_1000 >= (with_noise ? 700 : 990));
}

int main(void) {
    trial(-10, 1, false);
    trial(0, 1, false);
    trial(38, -1, false);
    trial(24, 1, true);
    trial(60, 1, false);
    xh_echo_diag_t d = {0};
    xh_echo_result_t r;
    static int16_t silence[N], periodic[N];
    assert(!xh_echo_diag_estimate(&d, &r));
    xh_echo_diag_feed(&d, silence, silence, N);
    assert(!xh_echo_diag_estimate(&d, &r));
    for (int i = 0; i < N; ++i) periodic[i] = i % 256 < 128 ? 1000 : -1000;
    xh_echo_diag_feed(&d, periodic, periodic, N);
    assert(!xh_echo_diag_estimate(&d, &r));
}
