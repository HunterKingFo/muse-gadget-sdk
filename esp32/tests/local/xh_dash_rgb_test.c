#include <assert.h>
#include "xh_status_rgb.h"

int main(void) {
    for (int conn = LED_STATE_BOOT; conn <= LED_STATE_ATTESTATION_FAILED; ++conn)
        for (int stage = XH_IDLE; stage <= XH_ENDED; ++stage)
            for (uint64_t t = 0; t < 2400; t += 150)
                assert(xh_status_rgb(true, conn, stage, t) == XH_RGB_OFF);

    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_IDLE, 0) == XH_RGB_IDLE);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_LISTENING, 0) == XH_RGB_LISTENING);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_RECORDING, 300) == XH_RGB_RECORDING);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_SENDING, 450) == XH_RGB_SENDING);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_THINKING, 0) == XH_RGB_WAITING);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_REPLY, 0) == XH_RGB_REPLY);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_ERROR, 0) == XH_RGB_RECORDING);
    assert(xh_status_rgb(false, LED_STATE_WS_CONNECTED, XH_ERROR, 300) == XH_RGB_OFF);
    assert(xh_status_rgb(false, LED_STATE_WS_DISCONNECTED, XH_REPLY, 0) == XH_RGB_SENDING);
    assert(xh_status_rgb(false, LED_STATE_WS_DISCONNECTED, XH_REPLY, 450) == XH_RGB_OFF);
    assert(xh_status_rgb(false, LED_STATE_PAIRING_CONFIRM_REQUIRED, XH_ERROR, 0) == XH_RGB_PAIRING);
    assert(xh_status_rgb(false, LED_STATE_PAIRING_CONFIRM_REQUIRED, XH_ERROR, 600) == XH_RGB_OFF);
    return 0;
}
