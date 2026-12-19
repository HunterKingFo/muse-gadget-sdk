#include <assert.h>
#include "xh_dash_timing.h"
int main(void) {
    assert(xh_toggle_speaker_volume(65,40)==0);
    assert(xh_toggle_speaker_volume(0,65)==65);
    assert(xh_toggle_speaker_volume(0,0)==60);
    assert(xh_toggle_speaker_volume(0,101)==60);
    assert(!xh_dashboard_should_sleep(61000,0,true,false,false,true));
    assert(xh_dashboard_should_sleep(61000,0,true,false,false,false));
    assert(!xh_dashboard_should_sleep(61000,0,true,true,false,false));
    return 0;
}
