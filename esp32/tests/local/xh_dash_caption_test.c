#include <assert.h>
#include <string.h>
#include "xh_dash_caption.h"
int main(void) {
    char text[176];
    xh_caption_normalize(text,sizeof(text),"你好😊👍🏽！☀️，加油💪");
    assert(!strcmp(text,"你好(笑)(讚)！(晴)，加油(加油)"));
    xh_caption_normalize(text,sizeof(text),"🇹🇼、🇺🇸、👩‍💻、1️⃣、✅、✓、×、𠮷");
    assert(!strcmp(text,"(台灣)、(旗)、(圖示)、1、(完成)、✓、×、𠮷"));
    xh_caption_normalize(text,sizeof(text),"記得 今天 送出\r\n第二行 ❤️");
    assert(!strcmp(text,"記得 今天 送出\n第二行 (愛心)"));
    xh_caption_normalize(text,5,"甲乙");
    assert(!strcmp(text,"甲"));
    xh_caption_normalize(text,5,"😊");
    assert(!strcmp(text,"?"));
    xh_caption_normalize(text,sizeof(text),"😀\xf0\x9f");
    assert(!strcmp(text,"(笑)??"));
    return 0;
}
