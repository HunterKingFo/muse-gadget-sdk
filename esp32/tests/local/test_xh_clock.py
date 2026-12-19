#!/usr/bin/env python3
"""Compile the real dashboard clock hooks with fake NTP/time service and events."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
STUB = r'''
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/time.h>
#include <time.h>
#include <string.h>
#include <assert.h>
#define CONFIG_HOMEHUB_SNTP_SERVER "time.facebook.com"
#define ESP_OK 0
#define IP_EVENT ((void*)1)
#define IP_EVENT_STA_GOT_IP 7
#define SNTP_SYNC_STATUS_COMPLETED 2
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(l) ((void)(l))
#define portEXIT_CRITICAL(l) ((void)(l))
typedef int esp_err_t;
typedef void *esp_event_base_t;
typedef struct { bool wait_for_sync; int num_of_servers; const char *servers[2]; } esp_sntp_config_t;
#define ESP_SNTP_SERVER_LIST(...) {__VA_ARGS__}
#define ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(n, list) {.wait_for_sync=true,.num_of_servers=(n),.servers=list}
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(server) {.wait_for_sync=true,.num_of_servers=1,.servers={server}}
static int64_t uptime;
static time_t global_wall;
static int sntp_inits, restarts, sync_status, config_servers;
static void (*registered)(void *, esp_event_base_t, int32_t, void *);
int64_t esp_timer_get_time(void) {return uptime;}
time_t fake_time(time_t *p) { if (p) *p=global_wall; return global_wall; }
#define time fake_time
void esp_sntp_set_sync_status(int status) {sync_status=status;}
esp_err_t esp_netif_sntp_init(esp_sntp_config_t const *c) {
    config_servers=c->num_of_servers;
    assert(strcmp(c->servers[0],CONFIG_HOMEHUB_SNTP_SERVER)==0);
    assert(c->num_of_servers==1 || strcmp(c->servers[1],"time.cloudflare.com")==0);
    assert(!c->wait_for_sync);
    return ++sntp_inits == 1 ? -1 : ESP_OK;
}
esp_err_t esp_netif_sntp_start(void) {++restarts; return ESP_OK;}
esp_err_t esp_event_handler_register(esp_event_base_t base, int id,
        void (*handler)(void *, esp_event_base_t, int32_t, void *), void *arg) {
    assert(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP && !arg && !registered);
    registered=handler;
    return ESP_OK;
}
'''
TEST = r'''
int main(void) {
#if CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306 && CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    assert(xh_dash_display_time()==0);
    global_wall=1680000000;
    assert(xh_dash_display_time()==global_wall);
#if !CONFIG_HOMEHUB_DEVICE_KEY_AUTH && !CONFIG_HOMEHUB_DAILY_WAKE && !CONFIG_MUSE_APP_VIEW
    xh_display_sntp_register();
    assert(registered && sntp_inits==0);
    registered(NULL,NULL,0,NULL);
    assert(sntp_inits==0);
    registered(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    registered(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    registered(NULL,IP_EVENT,IP_EVENT_STA_GOT_IP,NULL);
    assert(sntp_inits==2 && restarts==1 && config_servers==CONFIG_LWIP_SNTP_MAX_SERVERS);
    struct timeval tv={.tv_sec=0,.tv_usec=0};
    sntp_sync_time(&tv);
    assert(sync_status==0 && xh_dash_display_time()==global_wall);
    tv=(struct timeval){.tv_sec=1797657840,.tv_usec=750000};
    uptime=10000000;
    sntp_sync_time(&tv);
    assert(sync_status==SNTP_SYNC_STATUS_COMPLETED);
    assert(xh_dash_display_time()==1797657840);
    uptime+=300000;
    assert(xh_dash_display_time()==1797657841);
    assert(time(NULL)==1680000000);
#endif
#endif
    return 0;
}
'''


class XhClock(unittest.TestCase):
    def test_clock_profiles(self):
        source = (ROOT / "main/app.c").read_text()
        section = source.split("/* XH display clock begin */")[1].split(
            "/* XH display clock end */"
        )[0]
        self.assertNotIn("settimeofday(", section)
        self.assertNotIn("adjtime(", section)
        self.assertRegex(source, r"wifi_mgr_init\(\);\s*\n#if XH_DISPLAY_SNTP_ONLY\s*\n\s*xh_display_sntp_register\(\)")
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            program = base / "clock.c"
            program.write_text(STUB + "\n" + section + "\n" + TEST)
            for board, auth, wake, app_view, cap in (
                (1,0,0,0,2), (1,0,0,0,1), (1,1,0,0,2), (1,0,1,0,2), (1,0,0,1,2), (0,0,0,0,2)
            ):
                with self.subTest(board=board,auth=auth,wake=wake,app_view=app_view,cap=cap):
                    values = {
                        "CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306": board,
                        "CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI": board,
                        "CONFIG_HOMEHUB_DEVICE_KEY_AUTH": auth,
                        "CONFIG_HOMEHUB_DAILY_WAKE": wake,
                        "CONFIG_MUSE_APP_VIEW": app_view,
                        "CONFIG_LWIP_SNTP_MAX_SERVERS": cap,
                        "XH_DISPLAY_SNTP_ONLY": board and not(auth or wake or app_view),
                    }
                    flags = [f"-D{k}={int(v)}" for k,v in values.items()]
                    exe=base/"clock"
                    subprocess.run(["cc","-std=c11",*flags,str(program),"-o",str(exe)],check=True)
                    subprocess.run([str(exe)],check=True)
                    symbols=subprocess.check_output(["nm",str(exe)],text=True)
                    self.assertEqual("sntp_sync_time" in symbols, bool(board and not(auth or wake or app_view)))


if __name__ == "__main__":
    unittest.main()
