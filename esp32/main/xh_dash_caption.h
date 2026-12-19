#pragma once
#include <stdbool.h>
#include <string.h>
#include "xh_dash_layout.h"

static inline bool xh_caption_modifier(uint32_t cp) {
    return (cp>=0xfe00 && cp<=0xfe0f) || (cp>=0xe0100 && cp<=0xe01ef) ||
           (cp>=0x1f3fb && cp<=0x1f3ff) || (cp>=0xe0020 && cp<=0xe007f) || cp==0x20e3;
}
static inline bool xh_caption_regional_indicator(uint32_t cp) {
    return cp>=0x1f1e6 && cp<=0x1f1ff;
}
static inline const char *xh_caption_emoji_label(uint32_t cp) {
    if (cp==0x1f44d) return "(讚)";
    if (cp==0x1f44e) return "(不推)";
    if (cp==0x1f4aa) return "(加油)";
    if (cp==0x2764 || (cp>=0x1f493 && cp<=0x1f49f) || cp==0x1f970) return "(愛心)";
    if (cp==0x263a || (cp>=0x1f600 && cp<=0x1f60a) || cp==0x1f642 || cp==0x1f923) return "(笑)";
    if (cp==0x1f622 || cp==0x1f62d || cp==0x1f625) return "(哭)";
    if (cp==0x2705 || cp==0x2611) return "(完成)";
    if (cp==0x274c || cp==0x26d4) return "(禁止)";
    if (cp==0x26a0 || cp==0x2757 || cp==0x1f514) return "(提醒)";
    if (cp==0x2600) return "(晴)";
    if (cp==0x2601 || cp==0x26c5) return "(多雲)";
    if (cp==0x2614 || cp==0x1f327) return "(雨)";
    if (cp==0x1f389 || cp==0x1f38a) return "(慶祝)";
    if (cp==0x1f381) return "(禮物)";
    if (cp==0x1f4a1) return "(提示)";
    if (cp==0x1f525) return "(火)";
    if (cp==0x2728 || cp==0x2b50 || cp==0x1f31f) return "(星)";
    if (cp==0x1f4cc || cp==0x1f4cd) return "(標記)";
    if (cp==0x1f680) return "(火箭)";
    if (cp>=0x1f300 && cp<=0x1faff) return "(圖示)";
    return NULL;
}

// Presentation only. Captured/stored reply remains unmodified. Do not split UTF-8
// or an emoji label at the output boundary. Standard CJK and text symbols keep
// their original codepoints so the bitmap font and wrap rules can render them.
static inline void xh_caption_normalize(char *out,size_t cap,const char *s) {
    if (!cap) return;
    size_t used=0;
    while (*s) {
        uint32_t cp, next;
        const char *start=s;
        size_t n=xh_utf8_next(s,&cp);
        if (!n) break;
        s+=n;
        if (xh_caption_modifier(cp) || cp==0x200d || cp==0x200b || cp==0xfeff) continue;
        const char *label=xh_caption_emoji_label(cp);
        if (xh_caption_regional_indicator(cp)) {
            size_t k=xh_utf8_next(s,&next);
            label=(cp==0x1f1f9 && next==0x1f1fc) ? "(台灣)" : "(旗)";
            if (k && xh_caption_regional_indicator(next)) s+=k;
        } else {
            bool composite=false;
            for (;;) {
                size_t k=xh_utf8_next(s,&next);
                if (k && xh_caption_modifier(next)) { s+=k; continue; }
                if (k && next==0x200d && label) {
                    s+=k;
                    k=xh_utf8_next(s,&next);
                    if (k) s+=k;
                    composite=true;
                    continue;
                }
                break;
            }
            if (composite) label="(圖示)";
        }
        if (cp==0xa0 || (cp>=0x2000 && cp<=0x200a) || cp==0x202f || cp=='\t') label=" ";
        if (cp=='\r') {
            if (*s=='\n') continue;
            label="\n";
        }
        if (cp<0x20 && cp!='\n' && cp!='\t' && cp!='\r') continue;
        if (cp==0xfffd && n==1) label="?";
        if (label) {
            size_t m=strlen(label);
            if (used+m>=cap) {
                if (used+1<cap) out[used++]='?';
                break;
            }
            memcpy(out+used,label,m);
            used+=m;
        } else {
            if (used+n>=cap) break;
            memcpy(out+used,start,n);
            used+=n;
        }
    }
    out[used]=0;
}
