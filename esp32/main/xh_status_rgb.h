#pragma once

#include <stdint.h>
#include "led_status.h"
#include "xh_dashboard.h"

enum {
    XH_RGB_OFF          = 0x000000,
    XH_RGB_IDLE         = 0x000a00, // dim green
    XH_RGB_LISTENING    = 0x001818, // cyan
    XH_RGB_RECORDING    = 0x240000, // steady red
    XH_RGB_SENDING      = 0x1c0b00, // steady amber
    XH_RGB_WAITING      = 0x100020, // violet
    XH_RGB_REPLY        = 0x000424, // blue
    XH_RGB_PAIRING      = 0x120018, // magenta
};

// No feature (including wake-word standby) may light the pixel in sleep.
static inline uint32_t xh_status_rgb(bool asleep, led_state_t conn,
                                    xh_stage_t stage, uint64_t now_ms) {
    if (asleep) return XH_RGB_OFF;
    if (conn == LED_STATE_ERROR || conn == LED_STATE_DEVICE_RELINK_NEEDED ||
        conn == LED_STATE_DEVICE_REJECTED || conn == LED_STATE_VM_PROOF_MISMATCH ||
        conn == LED_STATE_ATTESTATION_FAILED ||
        (conn == LED_STATE_WS_CONNECTED && stage == XH_ERROR))
        return now_ms % 600 < 300 ? XH_RGB_RECORDING : XH_RGB_OFF;

    if (conn == LED_STATE_SETUP_IDLE || conn == LED_STATE_BLE_ADVERTISING ||
        conn == LED_STATE_BLE_CONNECTED || conn == LED_STATE_PAIRING_CONFIRM_REQUIRED ||
        conn == LED_STATE_UNPAIRED || conn == LED_STATE_DEVICE_WAITING_UNLOCK)
        return now_ms % 1200 < 600 ? XH_RGB_PAIRING : XH_RGB_OFF;

    if (conn != LED_STATE_WS_CONNECTED || stage == XH_CONNECTING)
        return now_ms % 900 < 450 ? XH_RGB_SENDING : XH_RGB_OFF;

    switch (stage) {
        case XH_LISTENING: return XH_RGB_LISTENING;
        case XH_RECORDING: return XH_RGB_RECORDING;
        case XH_SENDING:   return XH_RGB_SENDING;
        case XH_THINKING:  return XH_RGB_WAITING;
        case XH_REPLY:     return XH_RGB_REPLY;
        default:           return XH_RGB_IDLE;
    }
}
