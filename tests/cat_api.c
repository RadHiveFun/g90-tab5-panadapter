// Exercise the same CAT calls used by controls on the Tab5 and browser.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_NOT_SUPPORTED, ESP_ERR_NO_MEM,
       ESP_ERR_INVALID_STATE, ESP_ERR_TIMEOUT, pdPASS = 1 };
#include "receiver.h"

static int64_t now = 2000;
static rx_frame_t rx = {.epoch = 4, .sequence = 1, .start_us = 1500000, .time_ms = 2000,
    .dial = {.hz = 14074000, .mode = 1, .filter = 2, .freq_until = 3300, .mode_until = 3500}};
static int64_t esp_timer_get_time(void) { return now * 1000; }
uint32_t audio_g90_epoch(void) { return rx.epoch; }
bool receiver_latest(rx_frame_t *f) { *f = rx; return true; }
bool receiver_active(void) { return rx.sequence != 0; }
void receiver_stop(void) { rx.sequence = 0; }
void g90_cw_follow(uint32_t epoch, const char *mode, bool ready, bool page) {}
bool g90_cw_active(void) { return false; }
static uint16_t ui_get_cw_pitch_hz(void) { return 700; }
static uint32_t width;
static uint32_t ui_get_passband_width_hz(void) { return width; }
static void ui_update_passband_width(uint32_t n) { width = n; }
#ifdef CONFIG_G90_RADIO_CONTROL
static unsigned requests, last_field;
static int32_t last_value;
bool receiver_tune(uint32_t connection, uint8_t field, int32_t value)
{
    assert(connection == 7);
    ++requests;
    last_field = field;
    last_value = value;
    return true;
}
#endif
static uint32_t shown_hz;
static const char *shown_mode;
static bool cleared;
static void ui_update_frequency(uint32_t hz) { shown_hz = hz; }
static void ui_update_mode(const char *name) { shown_mode = name; }
static void ui_receiver_clear(void) { cleared = true; }
static void ui_receiver_stale(bool hz, bool mode)
{
    if (hz) shown_hz = 0;
    if (mode) shown_mode = "";
}
#define ui_refresh_freq_label(hz) assert(shown_hz == (hz))
#define ui_refresh_band_label(hz) ui_refresh_freq_label(hz)
#define ui_refresh_bandplan_strip(hz) ui_refresh_freq_label(hz)
#define ui_toast(...) ((void)0)
#define pdMS_TO_TICKS(n) (n)
#define vTaskDelete(task) ((void)0)
#define xTaskCreatePinnedToCore(...) pdPASS
static void vTaskDelay(int ticks);
#include "../main/cat/cat.c"

static void vTaskDelay(int ticks)
{
    // Run the actual status task through separate timeouts and then detach.
    if (now == 2000) {
        assert(shown_hz == 14074000 && !strcmp(shown_mode, "USB"));
        now = rx.time_ms = 3300;
    } else if (now == 3300) {
        assert(!shown_hz && !strcmp(shown_mode, "USB") && !cleared);
        now = rx.time_ms = 3500;
    } else if (now == 3500) {
        assert(!shown_hz && !*shown_mode && !cleared);
        now += ticks;
        rx = (rx_frame_t){0};
    } else {
        assert(cleared);
        cat_usb_shutdown();
    }
}

#ifdef CONFIG_G90_RADIO_CONTROL
static void check_passband(void)
{
    rx_frame_t saved = rx;
    unsigned before = requests;
    cat_kx3_status_t status;
    rx.dial.mode = CIV_UD;
    rx.dial.vfo_mode = true;
    rx.dial.until[CIV_IF_CODE] = now + 4000;
    const int points[][2] = {{0x28,3000}, {0x26,2800}, {0x14,1000}, {0x1a,1600}};
    for (size_t i=0; i<sizeof points/sizeof *points; i++) {
        rx.dial.value[CIV_IF_CODE] = points[i][0];
        follow_width(&rx);
        cat_get_kx3_status(&status);
        assert(status.radio_bandwidth_hz == points[i][1]);
        assert(width == (unsigned)points[i][1]);
    }
    // No manual bandwidth path may change the DSP or issue a radio request.
    assert(cat_kx3_set_bandwidth_hz(2400) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_set_passband_hz(1800) == ESP_ERR_NOT_SUPPORTED);
    cat_request_cw_passband(500);
    cat_request_ssb_bandwidth(3000);
    assert(width == 1600 && requests == before);
    rx.dial.until[CIV_IF_CODE] = now;
    follow_width(&rx);
    cat_get_kx3_status(&status);
    assert(status.radio_bandwidth_hz == CAT_KX3_UNKNOWN && status.if_code == CAT_KX3_UNKNOWN);
    rx.dial.until[CIV_IF_CODE] = now + 4000;
    follow_width(&rx);
    assert(width == 1600 && requests == before);
    rx.connection++;
    width = 0;
    follow_width(&rx);
    assert(width == 1600);
    rx.dial.mode = 5;
    assert(radio_width(&rx) == CAT_KX3_UNKNOWN);
    rx.dial.mode = CIV_LD;
    rx.dial.value[CIV_IF_CODE] = 19;
    assert(radio_width(&rx) == CAT_KX3_UNKNOWN);
    rx.dial.value[CIV_IF_CODE] = 41;
    assert(radio_width(&rx) == CAT_KX3_UNKNOWN);
    rx.dial.value[CIV_IF_CODE] = 37;
    assert(radio_width(&rx) == 2700);
    rx.dial.vfo_mode = false;
    assert(radio_width(&rx) == CAT_KX3_UNKNOWN);
    rx = saved;
    puts("PASS  G90S panel calibration, read-only passband, stale IF and reconnection");
}
#endif

int main(void)
{
    assert(cat_init() == ESP_OK && cat_is_ready());
    assert(cat_digital_rx_window_valid(1600000) && !cat_digital_rx_window_valid(1400000));
    assert(cat_radio_has_band("6") && cat_radio_has_band("20"));
    assert(!cat_radio_has_band(NULL));
    assert(cat_kx3_set_bandwidth_hz(2400) == ESP_ERR_NOT_SUPPORTED && width == 0);
#ifdef CONFIG_G90_RADIO_CONTROL
    rx.connection = 7;
    check_passband();
    assert(cat_set_frequency(14074100) == ESP_OK && last_field == CIV_FREQ && last_value == 14074100);
    assert(cat_set_frequency(50100000) == ESP_ERR_INVALID_ARG);
    assert(cat_set_mode("USB") == ESP_OK && last_field == CIV_MODE && last_value == 1);
    assert(cat_set_mode("CW-R") == ESP_OK && last_value == 7);
    assert(cat_set_mode("DiGi-R") == ESP_OK && last_value == 0);
    assert(cat_set_mode("RTTY") == ESP_OK && last_value == 0);
    assert(cat_set_mode("FT4") == ESP_OK && last_value == 1);
    assert(cat_kx3_set_cw_dial(14074000) == ESP_OK && last_value == 3);
    assert(cat_kx3_set_preamp(true) == ESP_ERR_NOT_SUPPORTED);
    rx.dial.until[CIV_PRE] = 3000;
    assert(cat_kx3_set_preamp(true) == ESP_OK && last_field == CIV_PRE);
    rx.dial.until[CIV_SMETER] = 3000;
    rx.dial.value[CIV_SMETER] = 120;
    kx3_smeter_reading_t meter;
    cat_get_kx3_smeter(&meter);
    assert(meter.valid && meter.db_above_s9 == 0);
    rx.ptt_sense = true;
    assert(cat_set_mode("USB") == ESP_ERR_INVALID_STATE);
    cat_get_kx3_smeter(&meter);
    assert(!meter.valid);
    rx.ptt_sense = false;
    assert(requests == 8);
    rx.dial.until[CIV_RF]=rx.dial.until[CIV_NBL]=rx.dial.until[CIV_AF]=3000;
    rx.dial.nb_unverified=rx.dial.rf_unverified=true;
    rx.dial.value[CIV_NBL]=255;
    cat_kx3_status_t g90;
    cat_get_kx3_status(&g90);
    assert(g90.rf_gain_raw==CAT_KX3_UNKNOWN && g90.noise_blanker_level==CAT_KX3_UNKNOWN);
    assert(cat_g90_set_rf_gain_raw(26)==ESP_ERR_NOT_SUPPORTED);
    assert(cat_g90_step_nb_level(false)==ESP_ERR_NOT_SUPPORTED);
    assert(cat_kx3_set_noise_blanker_level(204)==ESP_ERR_NOT_SUPPORTED);
    assert(requests==8);
    assert(cat_g90_step_af_gain(true)==ESP_OK && last_field==CIV_AF && last_value==10);
    rx.dial.value[CIV_AF]=9;
    assert(cat_g90_step_af_gain(false)==ESP_OK && last_value==0);
    rx.dial.nb_unverified=false;
    assert(cat_g90_step_nb_level(false)==ESP_OK && last_field==CIV_NBL && last_value==230);
    assert(cat_kx3_set_rit_hz(0)==ESP_ERR_NOT_SUPPORTED);
    rx.dial.until[CIV_RIT_ON]=rx.dial.until[CIV_RIT]=now+100;
    rx.dial.value[CIV_RIT_ON]=1;
    rx.dial.value[CIV_RIT]=-10;
    assert(cat_get_rit_hz()==-10 && cat_kx3_set_rit_hz(501)==ESP_ERR_INVALID_ARG);
    assert(cat_kx3_set_rit_hz(10)==ESP_OK && last_field==CIV_RIT && last_value==10);
    rx.dial.value[CIV_RIT]=CIV_RIT_UNKNOWN;
    assert(cat_kx3_set_rit_hz(-10)==ESP_ERR_NOT_SUPPORTED);
    assert(cat_kx3_set_rit_hz(0)==ESP_OK && last_value==0);
    rx.ptt_sense=true;
    assert(cat_kx3_set_rit_hz(0)==ESP_ERR_INVALID_STATE);
    rx.ptt_sense=false;
    rx.dial.until[CIV_RIT_ON]=rx.dial.until[CIV_RIT]=now;
    assert(cat_kx3_set_rit_hz(0)==ESP_ERR_NOT_SUPPORTED);
#else
    assert(cat_set_frequency(14074100) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_set_mode("USB") == ESP_ERR_NOT_SUPPORTED);
#endif
#ifdef CONFIG_G90_RADIO_CONTROL
    assert(cat_set_mode("U-D")==ESP_ERR_NOT_SUPPORTED);
    rx.dial.vfo_mode=true;
    assert(cat_set_mode("U-D")==ESP_OK && last_value==CIV_UD);
    assert(cat_set_mode("DiGi")==ESP_OK && last_value==CIV_UD);
    assert(cat_set_mode("PKTLSB")==ESP_OK && last_value==CIV_LD);
    assert(cat_set_mode("L-D")==ESP_OK && last_value==CIV_LD);
    assert(cat_set_mode("NFM")==ESP_OK && last_value==5);
    assert(cat_set_mode("FM")==ESP_OK && last_value==5);
    const char *upper[]={"FT8","FT4","JS8","WSPR","PSK31","PSK63","OLIVIA","WEFAX","NAVTEX"};
    for(size_t i=0;i<sizeof(upper)/sizeof(*upper);i++)
        assert(cat_set_mode(upper[i])==ESP_OK && last_field==CIV_MODE && last_value==CIV_UD);
    assert(cat_set_mode("RTTY")==ESP_OK && last_value==CIV_LD);
    uint32_t original=rx.dial.hz;
    rx.dial.hz=7165000;
    assert(cat_set_mode("SSTV")==ESP_OK && last_value==CIV_LD);
    rx.dial.hz=14230000;
    assert(cat_set_mode("SSTV")==ESP_OK && last_value==CIV_UD);
    rx.dial.hz=original;
    const char *direct[]={"LSB","USB","AM","CW",NULL,"FM",NULL,"CW-R","DiGi-R","DiGi"};
    for(int i=0;i<=CIV_UD;i++) {
        if(!direct[i]) continue;
        assert(cat_set_mode(direct[i])==ESP_OK && last_value==i);
        rx.dial.mode=i;
        assert(!strcmp(cat_get_mode_str(),direct[i]));
    }
    puts("PASS  G90 direct mode selection, readback names, all decoder modes and SSTV sidebands");
    rx.dial.mode=CIV_UD;
    assert(!strcmp(cat_get_mode_str(),"DiGi") && cat_kx3_data_a_fresh() && !cat_kx3_afsk_a());
    rx.dial.mode=CIV_LD;
    assert(!strcmp(cat_get_mode_str(),"DiGi-R") && cat_kx3_afsk_a() && !cat_kx3_data_a_fresh());
    rx.dial.mode=1;
    assert(!cat_kx3_data_a_fresh());
    rx.dial.vfo_mode=false;
#endif
    assert(cat_set_mode("TUNE") == ESP_ERR_NOT_SUPPORTED);
    char msg[64];
    assert(cat_send_external_cmd("TX;", 1, msg, sizeof msg) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_send_raw_cmd("TX;") == ESP_ERR_NOT_SUPPORTED);
    assert(!cat_request_cw_send("TEST") && !cat_kx3_tx_bench_active());
    assert(cat_kx3_tx_tone_begin(14074000, false, NULL) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_kx3_tx_pcm_begin(14074000, 0, 0, false, NULL, NULL) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_g90_media_data_begin(7165000, 7162600, 7163900, true, NULL) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_kx3_rtty_begin(0, 0, NULL) == ESP_ERR_NOT_SUPPORTED);
    assert(cat_kx3_voice_begin(14074000, 0, 0, NULL) == ESP_ERR_NOT_SUPPORTED);
    cat_user_pause_set(true);
    assert(!cat_is_ready() && cat_poll_is_paused());
    cat_user_pause_set(false);
    follow_radio(NULL);
    assert(!cat_host_is_up() && cleared);
    puts("PASS  CAT status to UI, separate dial/mode expiry, detach, pause, presets, control permissions and TX blocking");
}
