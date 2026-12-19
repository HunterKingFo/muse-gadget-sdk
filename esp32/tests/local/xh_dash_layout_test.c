#include <assert.h>
#include <string.h>
#include "xh_dash_layout.h"
int main(void) {
    xh_line_t rows[8];
    const char *han = "一二三四五六七八九十百千萬億你好世界";
    size_t n = xh_layout_lines(han, rows, 8);
    assert(n == 3);
    assert(rows[0].end == 24 && rows[1].start == 24 && rows[1].end == 48);
    assert(xh_layout_pages(n) == 2);
    assert(xh_layout_page(n, 0, 3000) == 0);
    assert(xh_layout_page(n, 3200, 3000) == 1);
    assert(xh_layout_page(n, 60000, 3000) == 1);
    const char *mixed = "AB1234567890你好A\n測試";
    n = xh_layout_lines(mixed, rows, 8);
    assert(n == 3 && rows[0].end == 18 && rows[1].end == 19 && rows[2].start == 20);
    const char *wrap = "一二三四五六七八，九";
    n = xh_layout_lines(wrap, rows, 8);
    assert(n == 2 && rows[0].end == 21 && rows[1].start == 21);
    const char *ascii = "seven six thirteen";
    n = xh_layout_lines(ascii,rows,8);
    assert(n == 2 && rows[0].end == 9 && rows[1].start == 10);
    const char *bad = "\xf0\x9f";
    uint32_t cp;
    assert(xh_utf8_next(bad,&cp) == 1 && cp == 0xfffd);
    assert(xh_layout_lines("",rows,8) == 0);
    return 0;
}
