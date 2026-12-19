/* Small in-memory timing diagnostic; never exports PCM. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <math.h>

enum { XH_ECHO_DECIMATE = 8, XH_ECHO_RING = 512, XH_ECHO_WINDOW = 128,
       XH_ECHO_MIN = -20, XH_ECHO_MAX = 120, XH_ECHO_STEP = 4 };

typedef struct {
    int16_t mic[XH_ECHO_RING], ref[XH_ECHO_RING];
    uint32_t count;
    unsigned write, phase;
    int32_t mic_sum, ref_sum;
} xh_echo_diag_t;

typedef struct {
    int lag_ms;             /* positive => reference leads mic */
    unsigned strength_1000; /* |Pearson r|, 0 to 1000 */
    int polarity;           /* +1 in phase, -1 inverted */
} xh_echo_result_t;

static inline void xh_echo_diag_feed(xh_echo_diag_t *d, const int16_t *mic,
                                     const int16_t *ref, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        d->mic_sum += mic[i];
        d->ref_sum += ref[i];
        if (++d->phase != XH_ECHO_DECIMATE) continue;
        d->mic[d->write] = d->mic_sum / XH_ECHO_DECIMATE;
        d->ref[d->write] = d->ref_sum / XH_ECHO_DECIMATE;
        d->write = (d->write + 1u) & (XH_ECHO_RING - 1u);
        if (d->count < XH_ECHO_RING) ++d->count;
        d->phase = 0;
        d->mic_sum = d->ref_sum = 0;
    }
}

static inline bool xh_echo_diag_estimate(const xh_echo_diag_t *d, xh_echo_result_t *out) {
    if (d->count < XH_ECHO_WINDOW - XH_ECHO_MIN + XH_ECHO_MAX) return false;
    const int n = XH_ECHO_WINDOW;
    /* Use the same mic window for all lags. Leave room for the 10 ms
     * negative-lag search, which reveals a reference tap arriving late. */
    const int first = (int)d->write - n + XH_ECHO_MIN;
    int64_t sm = 0, mm = 0;
    for (int i = 0; i < n; ++i) {
        const int m = d->mic[(unsigned)(first + i) & (XH_ECHO_RING - 1u)];
        sm += m; mm += (int64_t)m * m;
    }
    const int64_t vm = mm * n - sm * sm;
    /* Ignore DC and blocks with standard deviation less than 32 PCM units. */
    const int64_t min_var = (int64_t)n * n * 32 * 32;
    if (vm < min_var) return false;
    int best_lag = 0, polarity = 1;
    float best = 0.0f, scores[(XH_ECHO_MAX - XH_ECHO_MIN) / XH_ECHO_STEP + 1];
    for (int lag = XH_ECHO_MIN, idx = 0; lag <= XH_ECHO_MAX; lag += XH_ECHO_STEP, ++idx) {
        int64_t sr = 0, rr = 0, mr = 0;
        for (int i = 0; i < n; ++i) {
            const int m = d->mic[(unsigned)(first + i) & (XH_ECHO_RING - 1u)];
            const int r = d->ref[(unsigned)(first + i - lag) & (XH_ECHO_RING - 1u)];
            sr += r; rr += (int64_t)r * r; mr += (int64_t)m * r;
        }
        const int64_t vr = rr * n - sr * sr, cov = mr * n - sm * sr;
        scores[idx] = 0.0f;
        if (vr < min_var) continue;
        const float fcov = (float)cov;
        const float score = (fcov * fcov) / ((float)vm * (float)vr);
        scores[idx] = score;
        if (score > best) { best = score; best_lag = lag; polarity = cov < 0 ? -1 : 1; }
    }
    /* Reject weak and ambiguous periodic peaks. Ignore immediately
     * neighboring bins as broad speech peaks can span several milliseconds. */
    if (best < 0.2025f) return false; /* r < .45 */
    for (int lag = XH_ECHO_MIN, idx = 0; lag <= XH_ECHO_MAX; lag += XH_ECHO_STEP, ++idx) {
        if ((lag < best_lag - 2 * XH_ECHO_STEP || lag > best_lag + 2 * XH_ECHO_STEP) &&
            scores[idx] > best * 0.81f) return false;
    }
    out->lag_ms = best_lag / 2;
    out->strength_1000 = best >= 1.0f ? 1000 : (unsigned)(1000.0f * sqrtf(best) + 0.5f);
    out->polarity = polarity;
    return true;
}
