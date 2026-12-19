#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { uint16_t start, end; } xh_line_t;

// On malformed bytes consume one byte and substitute instead of getting stuck.
static inline size_t xh_utf8_next(const char *p, uint32_t *cp) {
    const unsigned char *s = (const unsigned char *)p;
    unsigned c = s[0];
    if (c < 128) { *cp = c; return c ? 1 : 0; }
    unsigned n = c >= 0xc2 && c <= 0xdf ? 2 : c >= 0xe0 && c <= 0xef ? 3 :
                 c >= 0xf0 && c <= 0xf4 ? 4 : 0;
    if (n) {
        uint32_t v = c & (0x7f >> n);
        for (unsigned i = 1; i < n; i++) {
            if ((s[i] & 0xc0) != 0x80) goto invalid;
            v = (v << 6) | (s[i] & 0x3f);
        }
        if ((n == 3 && v < 0x800) || (n == 4 && v < 0x10000) ||
            (v >= 0xd800 && v <= 0xdfff) || v > 0x10ffff) goto invalid;
        *cp = v;
        return n;
    }
invalid:
    *cp = 0xfffd;
    return 1;
}
static inline unsigned xh_cell_px(uint32_t cp) { return cp < 128 ? 8 : 16; }
static inline int xh_no_line_head(uint32_t cp) {
    return cp == 0x3001 || cp == 0x3002 || cp == 0xff0c || cp == 0xff0e ||
           cp == 0xff01 || cp == 0xff1f || cp == 0xff1a || cp == 0xff1b ||
           cp == 0x300d || cp == 0x300f || cp == 0xff09 || cp == 0x300b;
}
static inline size_t xh_layout_lines(const char *s, xh_line_t *rows, size_t cap) {
    size_t n = 0, at = 0;
    while (s[at] && n < cap) {
        while (s[at] == ' ' || s[at] == '\r' || s[at] == '\t') ++at;
        if (!s[at]) break;
        size_t start = at, prev = at, split = at;
        unsigned px = 0; uint32_t cp = 0;
        int all_latin = 1;
        while (s[at] && s[at] != '\n') {
            size_t len = xh_utf8_next(s + at, &cp);
            unsigned w = xh_cell_px(cp);
            if (px + w > 128) {
                if (xh_no_line_head(cp) && prev > start) at = prev;
                else if (all_latin && cp < 128 && cp != ' ' && split > start) at = split;
                break;
            }
            if (cp == ' ') split = at;
            if (cp >= 128) all_latin = 0;
            prev = at;
            px += w;
            at += len;
        }
        size_t end = at;
        while (end > start && s[end - 1] == ' ') --end;
        rows[n++] = (xh_line_t){ (uint16_t)start, (uint16_t)end };
        if (s[at] == '\n') ++at;
    }
    return n;
}
static inline size_t xh_layout_pages(size_t rows) { return (rows + 1) / 2; }
static inline size_t xh_layout_page(size_t rows, uint64_t elapsed_ms, unsigned period_ms) {
    size_t pages = xh_layout_pages(rows);
    uint64_t p = period_ms ? elapsed_ms / period_ms : 0;
    return !pages ? 0 : p < pages ? (size_t)p : pages - 1;
}
