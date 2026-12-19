#include <assert.h>
#include "xh_dash_timing.h"
int main(void) {
    xh_ending_t ending = {0};
    assert(!xh_hide_caption(&ending,0,1,false,true));
    assert(!xh_hide_caption(&ending,20000,1,false,true));
    assert(!xh_hide_caption(&ending,21000,1,true,false));
    assert(!xh_hide_caption(&ending,22000,1,true,true));
    assert(!xh_hide_caption(&ending,29999,1,true,true));
    assert(xh_hide_caption(&ending,30000,1,true,true));
    assert(!xh_hide_caption(&ending,30100,2,true,true));
    assert(!xh_hide_caption(&ending,38099,2,true,true));
    assert(xh_hide_caption(&ending,38100,2,true,true));
    assert(!xh_screen_expired(59999,0,true,false,false));
    assert(xh_screen_expired(60000,0,true,false,false));
    assert(!xh_screen_expired(70000,0,false,false,false));
    assert(!xh_screen_expired(70000,0,true,true,false));
    assert(!xh_screen_expired(70000,0,true,false,true));
    assert(!xh_screen_expired(70000,69900,true,false,false));
    return 0;
}
