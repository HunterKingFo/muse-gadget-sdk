#!/usr/bin/env python3
"""Render actual firmware framebuffer on host using deterministic peripheral stubs."""
from pathlib import Path
import argparse
import subprocess
import tempfile

from PIL import Image, ImageDraw, ImageFont

REPO = Path(__file__).resolve().parents[2]
STUB = r'''
#pragma once
typedef struct { int rssi; } wifi_ap_record_t;
#define ESP_OK 0
static inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t *out) { out->rssi=-61; return ESP_OK; }
'''
HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "pixel_font.h"
#define OLED_WIDTH 128
#define OLED_HEIGHT 64
#define OLED_PAGES (OLED_HEIGHT/8)
#define CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306 1
#define CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI 1
#include "xh_dashboard.h"
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)(x))
#define portEXIT_CRITICAL(x) ((void)(x))
typedef enum {LED_STATE_WS_CONNECTED, LED_STATE_WS_DISCONNECTED, LED_STATE_ERROR} led_state_t;
static int64_t tick=10000000;
static int64_t esp_timer_get_time(void) {return tick;}
static time_t fake_clock(time_t *out) {
    time_t t=1797657840; // 2026-12-19 13:24 Taipei time.
    if(out) *out=t;
    return t;
}
#define time fake_clock
static uint8_t s_oled_fb[OLED_WIDTH*OLED_PAGES];
static bool s_oled_dirty;
static bool stub_asleep;
static void *s_oled = (void *)1;
static int oled_cmds(const uint8_t *cmd, size_t n) {
    assert(n==1 && (cmd[0]==0xae || cmd[0]==0xaf));
    stub_asleep = cmd[0]==0xae;
    return 0;
}
static const char *s_oled_status;
static void oled_flush(void) {s_oled_dirty=false;}
#include "xh_dashboard.inc"
#undef time
static size_t pixel_count(int y0, int y1) {
    size_t n=0;
    for(int y=y0; y<y1; y++) for(int x=0; x<OLED_WIDTH; x++)
        n += (s_oled_fb[y/8*OLED_WIDTH+x] >> (y%8)) & 1;
    return n;
}
static void frame(int volume) {
    xh_dashboard_render(LED_STATE_WS_CONNECTED,volume);
    assert(pixel_count(0,8)>50 && pixel_count(9,31)>20);
    assert(fwrite(s_oled_fb,1,sizeof(s_oled_fb),stdout)==sizeof(s_oled_fb));
}
int main(void) {
    frame(60);
    xh_dash_stage(XH_CONNECTING); tick+=1400000; frame(60);
    xh_dash_stage(XH_LISTENING); xh_dash_mic(true,7500); tick+=3000000; frame(60);
    xh_dash_stage(XH_RECORDING); xh_dash_mic(true,4800); tick+=2000000; frame(65);
    xh_dash_stage(XH_REPLY); xh_dash_mic(false,0);
    xh_dash_caption("设备已连接😊！请确认网络设置，今天约30℃✓。臺灣繁體照常顯示。",false);
    frame(65);
    assert(pixel_count(32,48)>60 && pixel_count(48,64)>60);
    uint8_t page1[512]; memcpy(page1,s_oled_fb+512,sizeof(page1));
    tick+=4000000; frame(65);
    assert(memcmp(page1,s_oled_fb+512,sizeof(page1))!=0);

    xh_dash_caption_done();
    xh_dash_stage(XH_IDLE);
    for (int i=0;i<12;i++) {
        tick+=4000000;
        xh_dashboard_render(LED_STATE_WS_CONNECTED,65);
    }
    assert(!stub_asleep && pixel_count(32,64)==0);
    assert(xh_dash_key(0)); // Chord restores last reply; never changes volume.
    xh_dashboard_render(LED_STATE_WS_CONNECTED,65);
    assert(memcmp(page1,s_oled_fb+512,sizeof(page1))==0);
    assert(xh_dash_key(+1)); // Replay page two.
    xh_dashboard_render(LED_STATE_WS_CONNECTED,65);
    assert(memcmp(page1,s_oled_fb+512,sizeof(page1))!=0);
    assert(xh_dash_key(0));
    tick+=61000000; xh_dashboard_render(LED_STATE_WS_CONNECTED,65);
    assert(stub_asleep);
    assert(!xh_dash_key(-1)); // Volume keys wake, and still adjust volume.
    xh_dashboard_render(LED_STATE_WS_CONNECTED,60);
    assert(!stub_asleep);
    tick+=61000000; xh_dashboard_render(LED_STATE_WS_CONNECTED,60);
    assert(stub_asleep);
    xh_dash_activity(); // The press handler wakes without consuming BOOT.
    xh_dashboard_render(LED_STATE_WS_CONNECTED,60);
    assert(!stub_asleep);
    xh_dash_long_key(+1);
    assert(xh_state.always_on);
    tick+=61000000; xh_dashboard_render(LED_STATE_WS_CONNECTED,60);
    assert(!stub_asleep);
    xh_dash_long_key(+1);
    assert(!xh_state.always_on);
    tick+=61000000; xh_dashboard_render(LED_STATE_WS_CONNECTED,60);
    assert(stub_asleep);
    xh_state.speaker=65;
    xh_state.remembered=65;
    xh_dash_long_key(-1);
    assert(xh_state.speaker==0);
    xh_dash_long_key(-1);
    assert(xh_state.speaker==65);
    return 0;
}
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    with tempfile.TemporaryDirectory(prefix="xh-oled-") as path:
        path = Path(path)
        (path / "esp_wifi.h").write_text(STUB)
        (path / "preview.c").write_text(HARNESS)
        exe = path / "preview"
        subprocess.run(
            ["cc", "-Wall", "-Wextra", "-Werror", "-std=gnu11",
             "-I", str(path), "-I", str(REPO / "main"), str(path / "preview.c"),
             str(REPO / "main/pixel_font.c"), "-lz", "-o", str(exe)], check=True
        )
        screens = subprocess.check_output([str(exe)])
    images = ["1   Standby", "2   Connecting", "3   Listening",
              "4   Recording", "5   Reply  /  First page", "6   Reply  /  Next page"]
    assert len(screens) == 1024 * len(images)
    scale = 4
    canvas = Image.new("RGB", (1144, 1114), "#10161c")
    draw = ImageDraw.Draw(canvas)
    def font(size):
        try:
            return ImageFont.truetype("/System/Library/Fonts/HelveticaNeue.ttc", size)
        except OSError:
            return ImageFont.load_default(size=size)
    draw.text((42, 33), "Muse OLED dashboard v5", "#f3f8fb", font(35))
    draw.text((43, 78), "XH-S3E  /  128 × 64  /  Actual renderer with simulated inputs, not a board photo",
              "#b6c9d7", font(21))
    for idx, label in enumerate(images):
        x, y = 42 + (idx % 2) * 550, 133 + (idx // 2) * 310
        data = screens[idx * 1024:(idx + 1) * 1024]
        screen = Image.new("RGB",(128,64),"#040809")
        pix = screen.load()
        for yy in range(64):
            for xx in range(128):
                if (data[yy//8*128+xx] >> (yy%8)) & 1:
                    pix[xx,yy] = (171,238,255)
        draw.rounded_rectangle((x-4,y-4,x+128*scale+3,y+64*scale+3), radius=8,
                               fill="#354651")
        canvas.paste(screen.resize((128*scale,64*scale),Image.Resampling.NEAREST),(x,y))
        draw.text((x,y+268),label,"#c6d6e0",font(21))
    args.output.parent.mkdir(parents=True,exist_ok=True)
    canvas.save(args.output)


if __name__ == "__main__":
    main()
