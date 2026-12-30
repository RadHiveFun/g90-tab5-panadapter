// Original Tab5 CAT API backed by one G90 USB owner. Never open another CDC
// handle here. Both native and remote requests use the same typed interface.
#include "cat.h"
#include "receiver.h"
#include "g90_cw.h"
#include "audio.h"
#include "ui.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>

_Static_assert(CAT_RIT_MAX_HZ == CIV_RIT_LIMIT && CAT_KX3_UNKNOWN == CIV_RIT_UNKNOWN,
               "G90 RIT limits and unknown sentinel must match the wire codec");

static atomic_bool started, paused, cw_page;
static atomic_uint holds;
// This list also builds the native preset buttons and browser drop-downs.
// Preserve the reference list. Enforce the G90 range in request() and CI-V.
static const cat_band_entry_t bands[] = {
    {"160",1900000}, {"80",3600000}, {"60",5357000}, {"40",7100000},
    {"30",10125000}, {"20",14200000}, {"17",18100000}, {"15",21200000},
    {"12",24930000}, {"10",28500000}, {"6",50100000},
};

const cat_band_entry_t *cat_get_band_list(int *count)
{
    if (count) *count = sizeof(bands)/sizeof(bands[0]);
    return bands;
}
bool cat_radio_has_band(const char *name)
{
    if (name) for (size_t i=0; i<sizeof(bands)/sizeof(bands[0]); ++i)
        if (!strcmp(bands[i].name, name)) return true;
    return false;
}

static rx_frame_t snapshot(void)
{
    rx_frame_t f = {0};
    int64_t now = esp_timer_get_time()/1000;
    if (!receiver_latest(&f) || !f.time_ms || now - f.time_ms >= 500 || paused)
        f.dial = (dial_t){0};
    if (now >= f.dial.freq_until) f.dial.hz = 0;
    if (now >= f.dial.mode_until) f.dial.mode_until = 0;
    return f;
}

static const char *mode_name(const dial_t *dial)
{
    if (!dial->mode_until) return "";
    if (dial->mode == 7) return "CW-R";
    if (dial->mode == 5) return "FM";
    if (dial->mode == CIV_UD) return "DiGi";
    if (dial->mode == CIV_LD) return "DiGi-R";
    const char *s = civ_mode(dial->mode);
    return s ? s : "";
}

uint32_t cat_get_frequency(void) { return snapshot().dial.hz; }
uint32_t cat_g90_connection(void)
{
#ifdef CONFIG_G90_RADIO_CONTROL
    return snapshot().connection;
#else
    return 0;
#endif
}
uint32_t cat_quantise_dial_hz(uint32_t hz) { return hz; }
const char *cat_get_mode_str(void) { rx_frame_t f = snapshot(); return mode_name(&f.dial); }
bool cat_is_ready(void) { rx_frame_t f = snapshot(); return f.dial.hz && f.dial.mode_until; }
bool cat_host_is_up(void) { return started; }
bool cat_get_iq_mode_confirmed(void) { return receiver_active(); }
bool cat_kx3_dial_fresh(void) { return cat_get_frequency() != 0; }
bool cat_digital_rx_window_valid(int64_t start_us)
{
    rx_frame_t f = snapshot();
    if (!started) return true;  // local line input has no CDC session
    return f.sequence && f.start_us <= start_us &&
           esp_timer_get_time()/1000 - f.time_ms < 500 && f.epoch == audio_g90_epoch();
}
int64_t cat_last_rx_us(void)
{
    rx_frame_t f = snapshot();
    int64_t until = f.dial.freq_until > f.dial.mode_until ? f.dial.freq_until : f.dial.mode_until;
    return until > CIV_STALE_MS ? (until - CIV_STALE_MS)*1000 : 0;
}

static int reading(const rx_frame_t *f, uint8_t field)
{
#ifdef CONFIG_G90_RADIO_CONTROL
    if (civ_level_unverified(&f->dial, field)) return CAT_KX3_UNKNOWN;
#endif
    if (!f->dial.hz || !f->dial.mode_until ||
        esp_timer_get_time()/1000 >= f->dial.until[field]) return CAT_KX3_UNKNOWN;
    return f->dial.value[field];
}

// G90S U-D reports 0x14 at B1000, 0x1a at B1600, 0x26 at B2800
// and 0x28 at B3000. This is a binary index, independent of level BCD.
// Keep the raw IF code independent of the DSP and of the filter group.
static int radio_width(const rx_frame_t *f)
{
#ifdef CONFIG_G90_RADIO_CONTROL
    int code = reading(f, CIV_IF_CODE);
    if (f->dial.vfo_mode && civ_ssb_mode(f->dial.mode) && code >= 20 && code <= 40)
        return (code-10)*100;
#endif
    return CAT_KX3_UNKNOWN;
}

#ifdef CONFIG_G90_RADIO_CONTROL
// Keep the I/Q passband aligned with each confirmed radio width.
// A busy display lock is retried on the next status update.
static void follow_width(const rx_frame_t *f)
{
    int hz = radio_width(f);
    if (hz > 0 && ui_get_passband_width_hz() != (uint32_t)hz)
        ui_update_passband_width(hz);
}
#endif

static esp_err_t request_frame(rx_frame_t f, uint8_t field, int32_t value)
{
#ifdef CONFIG_G90_RADIO_CONTROL
    if (!f.dial.hz || !f.dial.mode_until || !f.sequence || cat_poll_is_paused())
        return ESP_ERR_INVALID_STATE;
    if (!civ_writable(field, value)) return ESP_ERR_INVALID_ARG;
    if (f.ptt_sense || reading(&f, CIV_RXTX) == 1) return ESP_ERR_INVALID_STATE;
    // An addressed but ambiguous negative reply can only be cleared. It
    // cannot be stepped, or used once it has expired. Echoes never qualify.
    bool clear_rit = field == CIV_RIT && value == 0 &&
                     reading(&f, CIV_RIT_ON) == 1 &&
                     f.dial.until[CIV_RIT] > esp_timer_get_time()/1000;
    if (field > CIV_MODE && !clear_rit && reading(&f, field) == CAT_KX3_UNKNOWN)
        return ESP_ERR_NOT_SUPPORTED;
    if (field == CIV_MODE && (f.dial.filter < 1 || f.dial.filter > 3)) return ESP_ERR_NOT_SUPPORTED;
    return receiver_tune(f.connection, field, value) ? ESP_OK : ESP_ERR_TIMEOUT;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
static esp_err_t request(uint8_t field, int32_t value)
{
    return request_frame(snapshot(), field, value);
}
esp_err_t cat_set_frequency(uint32_t hz) { return request(CIV_FREQ, hz); }
esp_err_t cat_set_frequency_forced(uint32_t hz) { return cat_set_frequency(hz); }
esp_err_t cat_kx3_set_cw_dial(uint32_t hz)
{
    if (!cat_is_ready()) return ESP_ERR_INVALID_STATE;
    if (hz && hz != cat_get_frequency()) {
        esp_err_t result = cat_set_frequency(hz);
        if (result != ESP_OK) return result;
    }
    return !strncmp(cat_get_mode_str(), "CW", 2) ? ESP_OK : request(CIV_MODE, 3);
}
esp_err_t cat_set_mode(const char *mode)
{
    if (!mode || !*mode) return ESP_ERR_INVALID_ARG;
    rx_frame_t f = snapshot();
    // Older firmware can still use voice sidebands for decoder pages.
    // Explicit requests for a G90 data mode require actual data-flag support.
    static const char *const upper[] = {"DiGi","DATA A","FT8","FT4","WSPR","JS8",
                                        "PSK31","PSK63","OLIVIA","WEFAX","NAVTEX"};
    if (!strcasecmp(mode, "SSTV")) mode = f.dial.hz < 10000000 ? "DiGi-R" : "DiGi";
    for (size_t i=0; i<sizeof(upper)/sizeof(*upper); ++i)
        if (!strcasecmp(mode, upper[i])) mode = f.dial.vfo_mode ? "U-D" : "USB";
    if (!strcasecmp(mode, "DiGi-R") || !strcasecmp(mode, "AFSK A") ||
        !strcasecmp(mode, "RTTY") || !strcasecmp(mode, "FSK"))
        mode = f.dial.vfo_mode ? "L-D" : "LSB";
    if (!strcasecmp(mode,"PKTUSB") || !strcasecmp(mode,"USB-D")) mode = "U-D";
    if (!strcasecmp(mode,"PKTLSB") || !strcasecmp(mode,"LSB-D")) mode = "L-D";
    for (int i=0; i<=CIV_UD; ++i) {
        dial_t d = {.mode_until=1, .mode=i};
        if (!civ_mode(i) || (strcasecmp(mode,mode_name(&d)) && strcasecmp(mode,civ_mode(i)))) continue;
        if (i >= CIV_LD && !f.dial.vfo_mode) return ESP_ERR_NOT_SUPPORTED;
        return request_frame(f, CIV_MODE, i);
    }
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t cat_kx3_set_mode(const char *mode) { return cat_set_mode(mode); }
void cat_request_mode(const char *mode) { (void)cat_set_mode(mode); }
void cat_poll_hold(cat_hold_t who) { atomic_fetch_or(&holds, who); }
void cat_poll_release(cat_hold_t who) { atomic_fetch_and(&holds, ~(unsigned)who); }
bool cat_poll_held_by_other(cat_hold_t me) { return (holds & ~(unsigned)me) != 0; }
bool cat_poll_is_paused(void) { return paused || holds; }
bool cat_user_pause_active(void) { return paused; }
void cat_user_pause_set(bool state) { paused = state; }
void cat_usb_shutdown(void) { started = false; receiver_stop(); }

static void follow_radio(void *arg)
{
    uint32_t last_hz = 0, last_epoch = 0;
    const char *last_mode = "";
    bool live = false;
    const char *last_error = NULL;
    while (started) {
        rx_frame_t f = snapshot();
        bool iq = receiver_active();
        const char *mode = mode_name(&f.dial);
        g90_cw_follow(f.epoch, mode, iq && f.dial.hz && !f.ptt_sense &&
                       reading(&f, CIV_RXTX) != 1 && !cat_poll_is_paused(), cw_page);
        bool changed = f.epoch != last_epoch;
        if (live && !iq) ui_receiver_clear();
        if (f.dial.hz && (changed || last_hz != f.dial.hz)) ui_update_frequency(f.dial.hz);
        if (f.dial.hz) {
            ui_refresh_band_label(f.dial.hz);
            ui_refresh_freq_label(f.dial.hz);
            ui_refresh_bandplan_strip(f.dial.hz);
        }
        if (*mode && (changed || strcmp(mode, last_mode))) ui_update_mode(mode);
#ifdef CONFIG_G90_RADIO_CONTROL
        follow_width(&f);
#endif
        if (!f.dial.hz || !*mode) ui_receiver_stale(!f.dial.hz, !*mode);
        if (iq) last_error = NULL;
        else if (f.state && f.state != last_error && strcmp(f.state, "Checking adapter") &&
                 strcmp(f.state, "Waiting for USB") && strcmp(f.state, "Selecting J2 I/Q") &&
                 strcmp(f.state, "Checking ACC") && strcmp(f.state, "Dial changed")) {
            ui_toast(f.state);
            last_error = f.state;
        }
#ifdef CONFIG_G90_RADIO_CONTROL
        static int previous;
        if (f.tuning == TUNE_FAILED && previous != TUNE_FAILED) {
            const char *level = f.mismatch == CIV_AF ? "AF gain" :
                                f.mismatch == CIV_RF ? "RF gain" :
                                f.mismatch == CIV_NBL ? "NB level" : NULL;
            if (level) {
                char msg[64];
                snprintf(msg, sizeof(msg), "G90 reports %s at %d%%", level,
                         (int)((f.returned * 100 + 127) / 255));
                ui_toast(msg);
            } else if (f.mismatch) ui_toast("G90 returned a different value");
            else ui_toast("G90 change unconfirmed");
        }
        previous = f.tuning;
#endif
        live = iq;
        last_hz = f.dial.hz;
        last_mode = mode;
        last_epoch = f.epoch;
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    vTaskDelete(NULL);
}

esp_err_t cat_init(void)
{
    started = true;
    return xTaskCreatePinnedToCore(follow_radio, "cat_status", 8192, NULL, 3, NULL, 0) == pdPASS ?
           ESP_OK : ESP_ERR_NO_MEM;
}

// No raw, external, amplifier or keying command reaches CI-V.
esp_err_t cat_send_external_cmd(const char *cmd, int sockfd, char *err, size_t err_len)
{
    if (err && err_len) snprintf(err, err_len, "Raw CAT disabled on G90");
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t cat_send_raw_cmd(const char *fmt, ...) { return ESP_ERR_NOT_SUPPORTED; }

void cat_get_kx3_status(cat_kx3_status_t *out)
{
    if (!out) return;
    rx_frame_t f = snapshot();
    int rf = reading(&f, CIV_RF);
    *out = (cat_kx3_status_t){
        .filter = f.dial.mode_until ? f.dial.filter : CAT_KX3_UNKNOWN,
        .radio_bandwidth_hz = radio_width(&f),
        .cw_pitch_raw = reading(&f, CIV_PITCH),
        .radio_mode = f.dial.mode_until ? civ_mode(f.dial.mode) : NULL,
        .if_code = reading(&f, CIV_IF_CODE),
        .af_gain_raw = reading(&f, CIV_AF), .rf_gain_raw = rf,
        .rf_gain_db = CAT_KX3_UNKNOWN, .preamp_on = reading(&f, CIV_PRE),
        .attenuator_on = reading(&f, CIV_ATT), .agc_speed = reading(&f, CIV_AGC),
        .noise_blanker_on = reading(&f, CIV_NB), .noise_blanker_level = reading(&f, CIV_NBL),
        .rit_on = reading(&f, CIV_RIT_ON), .rit_offset_hz = reading(&f, CIV_RIT),
        .data_submode = !f.dial.mode_until ? CAT_KX3_UNKNOWN :
                        f.dial.mode == CIV_UD ? 0 : f.dial.mode == CIV_LD ? 1 :
                        !f.dial.vfo_mode && f.dial.mode < 2 ? 1 - f.dial.mode : CAT_KX3_UNKNOWN,
    };
}

void cat_get_kx3_smeter(kx3_smeter_reading_t *out)
{
    if (!out) return;
    rx_frame_t f = snapshot();
    int raw = reading(&f, CIV_SMETER);
    *out = (kx3_smeter_reading_t){.raw = raw, .k3_mode = -1};
    if (raw < 0 || f.ptt_sense || reading(&f, CIV_RXTX) == 1) return;
    // Nominal G90 meter scale. Relative, not a calibrated dBm measurement.
    out->valid = true;
    out->age_ms = esp_timer_get_time()/1000 - (f.dial.until[CIV_SMETER] - CIV_STALE_MS);
    out->db_above_s9 = (raw - 120) * (raw < 120 ? 54.f/120.f : 60.f/121.f);
}

esp_err_t cat_kx3_set_bandwidth_hz(int hz)
{
    // Retain the shared CAT API for callers built against the KX3 port.
    (void)hz;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t cat_set_passband_hz(uint32_t hz) { return cat_kx3_set_bandwidth_hz(hz); }
static esp_err_t step_level(uint8_t field, bool up)
{
#ifdef CONFIG_G90_RADIO_CONTROL
    rx_frame_t f = snapshot();
    int target = civ_step_level(field, reading(&f, field), up);
    if (target >= 0) return request_frame(f, field, target);
#endif
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t cat_g90_step_af_gain(bool up) { return step_level(CIV_AF, up); }
esp_err_t cat_g90_step_rf_gain(bool up) { return step_level(CIV_RF, up); }
esp_err_t cat_g90_step_nb_level(bool up) { return step_level(CIV_NBL, up); }
esp_err_t cat_kx3_set_af_gain_raw(int raw) { return request(CIV_AF, raw); }
esp_err_t cat_g90_set_rf_gain_raw(int raw) { return request(CIV_RF, raw); }
esp_err_t cat_kx3_set_rf_gain_db(int db) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_set_preamp(bool on) { return request(CIV_PRE, on); }
esp_err_t cat_kx3_set_attenuator(bool on) { return request(CIV_ATT, on); }
esp_err_t cat_g90_set_agc(int mode) { return request(CIV_AGC, mode); }
esp_err_t cat_kx3_set_agc_fast(bool fast) { return cat_g90_set_agc(fast ? 1 : 2); }
esp_err_t cat_kx3_set_noise_blanker(bool on) { return request(CIV_NB, on); }
esp_err_t cat_kx3_set_noise_blanker_level(int level) { return request(CIV_NBL, level); }
esp_err_t cat_kx3_set_rit_hz(int hz)
{
    rx_frame_t f = snapshot();
    if (reading(&f, CIV_RIT_ON) < 0) return ESP_ERR_NOT_SUPPORTED;
    return request_frame(f, CIV_RIT, hz);
}
esp_err_t cat_kx3_tx_tone_begin(uint32_t dial, bool extended, const volatile bool *stop) { return ESP_ERR_NOT_SUPPORTED; }
#ifndef CONFIG_G90_TX
esp_err_t cat_kx3_tx_pcm_begin(uint32_t dial, uint32_t rf_lo_hz, uint32_t rf_hi_hz, bool bench, const volatile bool *active, const volatile bool *cancel) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_tx_bench_stream_heartbeat(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_g90_media_data_begin(uint32_t dial, uint32_t lo, uint32_t hi, bool lower, const volatile bool *stop) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_voice_begin(uint32_t dial, uint32_t lo, uint32_t hi, const volatile bool *stop) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_media_heartbeat(uint32_t dial, char ssb) { return ESP_ERR_NOT_SUPPORTED; }
bool cat_kx3_rtty_dial_valid(uint32_t dial) { return false; }
esp_err_t cat_kx3_rtty_begin(uint32_t lo, uint32_t hi, bool (*still_ready)(void)) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_rtty_heartbeat(uint32_t dial) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_kx3_tx_bench_end(void) { return ESP_ERR_NOT_SUPPORTED; }
bool cat_kx3_tx_bench_active(void) { return false; }
#endif
bool cat_kx3_is_transmitting(void)
{
    rx_frame_t f = snapshot();
    return cat_kx3_tx_bench_active() || f.ptt_sense || reading(&f, CIV_RXTX) == 1;
}
bool cat_kx3_rx_blocked_by_tx(void) { return cat_kx3_is_transmitting(); }
// Keep the local audio filter, CW decoder and dial cursor on the same carrier.
// The CI-V sidetone is an uncalibrated level. Use the existing CW pitch setting.
int cat_get_cw_offset_hz(void) { return ui_get_cw_pitch_hz(); }
int cat_get_kx3_if_center_hz(void) { return cat_get_cw_offset_hz(); }
static bool data_mode_fresh(bool upper)
{
    rx_frame_t f = snapshot();
    int expected = f.dial.vfo_mode ? (upper ? CIV_UD : CIV_LD) : (upper ? 1 : 0);
    return f.dial.hz && f.dial.mode_until && f.dial.mode == expected;
}
bool cat_kx3_afsk_a(void) { return data_mode_fresh(false); }
bool cat_kx3_data_a_fresh(void) { return data_mode_fresh(true); }
uint32_t cat_get_kx3_if_center_revision(void) { return 0; }
void cat_request_split_read(void) {  }
int cat_get_split_state(void) { return -1; }
uint8_t cat_cw_filter_mask(void) { return 0; }
uint16_t cat_cw_filter_width(int idx) { return 0; }
bool cat_apply_cw_profile(uint16_t centre_hz, uint8_t mask) { return false; }
bool cat_cw_tx_offset_engaged(void) { return false; }
int cat_kx3_amp_state(void) { return 4; }
int cat_kx3_amp_band_mv(void) { return 0; }
int cat_probe_extra_cdc_ports(void) { return -1; }
int cat_probe_terminal(void) { return -1; }
const char * cat_get_qmx_fw(void) { return ""; }
const char * cat_get_qmx_uid(void) { return ""; }
bool cat_qmx_fw_at_least(int major, int minor, int patch) { return false; }
esp_err_t cat_gps_gp_sync(int *out_y, int *out_mo, int *out_d, int *out_h, int *out_mi, int *out_s, int64_t *out_flip_us) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_gps_gp_probe(int secs, int gap_ms, bool use_tm, cat_gp_probe_t *out) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_ta_latency_probe(int count, int interval_ms, bool logged, cat_ta_probe_t *out) { return ESP_ERR_NOT_SUPPORTED; }
bool cat_gps_gp_parse(const char *resp, size_t len, int *y, int *mo, int *d, int *h, int *mi, int *s) { return false; }
bool cat_qmx_gps_position(double *lat, double *lon) { return false; }
bool cat_qmx_gps_source_internal(void) { return false; }
bool cat_qmx_gps_source_known(void) { return false; }
int cat_qmx_usb_serial_ports(void) { return 1; }
bool cat_get_vox_disabled(void) { return false; }
esp_err_t cat_query_power_swr(float *power_w, float *swr) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_pwr_swr_async_send(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_pwr_swr_async_read(float *power_w, float *swr) { return ESP_ERR_NOT_SUPPORTED; }
void cat_tune_poll_set_active(bool active) {  }
void cat_request_pa_voltage_x10(uint16_t v_x10) {  }
void cat_request_pa_voltage_x10_noting_prior(uint16_t v_x10) {  }
void cat_query_pa_voltage(void) {  }
int16_t cat_get_pa_voltage_x10(void) { return -1; }
bool cat_pa_voltage_settled(void) { return false; }
void cat_request_ssb_bandwidth(uint32_t hz) { (void)cat_set_passband_hz(hz); }
void cat_request_af_gain(uint16_t ag) { (void)request(CIV_AF, ag); }
void cat_query_af_gain(void) {  }
int cat_get_af_gain(void) { rx_frame_t f = snapshot(); int a = reading(&f,CIV_AF); return a < 0 ? -1 : a; }
void cat_request_sidetone_vol(uint16_t v) {  }
void cat_request_sidetone_absolute(bool absolute) {  }
void cat_query_sidetone(void) {  }
int cat_get_sidetone_vol(void) { return -1; }
int cat_get_sidetone_absolute(void) { return -1; }
uint16_t cat_sidetone_vol_max(void) { return 0; }
void cat_sidetone_set_automirror(bool on) {  }
bool cat_sidetone_automirror_active(void) { return false; }
void cat_sidetone_mirror_from_af_gain(uint16_t ag) {  }
void cat_request_cw_qsk_mode(const char *mode) {  }
void cat_request_cw_qsk_delay(int ms) {  }
void cat_query_cw_qsk(void) {  }
const char * cat_get_cw_qsk_mode(void) { return ""; }
int cat_get_cw_qsk_delay(void) { return -1; }
static const char *const modes[CW_QSK_MODE_COUNT] = {"","","","","",""};
const char *const * cat_cw_qsk_modes(void) { return modes; }
void cat_request_keyer_wpm(uint16_t wpm)
{
    if (wpm >= 5 && wpm <= 50) (void)request(CIV_WPM, ((wpm - 5)*255 + 22)/45);
}
void cat_query_keyer_wpm(void) {  }
int cat_get_keyer_wpm(void)
{
    rx_frame_t f = snapshot();
    int raw = reading(&f, CIV_WPM);
    return raw < 0 ? -1 : 5 + (raw*45 + 127)/255;
}
void cat_request_rf_gain(uint8_t db) {  }
void cat_request_rit_hz(int hz) { (void)cat_kx3_set_rit_hz(hz); }
int cat_get_rit_hz(void)
{
    rx_frame_t f = snapshot();
    int off = reading(&f, CIV_RIT);
    return off != CAT_KX3_UNKNOWN && reading(&f, CIV_RIT_ON) == 1 ? off : 0;
}
void cat_query_rf_gain(void) {  }
int cat_get_rf_gain(void) { return -1; }
void cat_request_iq_reassert(void) {  }
bool cat_link_silent_hook(void) { return false; }
void cat_request_cw_passband(uint32_t hz) { (void)cat_set_passband_hz(hz); }
bool cat_request_cw_send(const char *text) { return false; }
int cat_cw_send_cancel(void) { return 0; }
int cat_cw_send_queued(void) { return 0; }
int cat_get_cw_tx_remaining(void) { return -1; }
bool cat_kx3_cw_receiving(void) { return g90_cw_active(); }
bool cat_kx3_cw_busy(void) { return false; }
unsigned cat_kx3_cw_epoch(void) { return audio_g90_epoch(); }
const char * cat_kx3_cw_error(void) { return "G90 RX only"; }
bool cat_radio_transmitting(void) { return cat_kx3_is_transmitting(); }
uint32_t cat_link_gen(void) { return audio_g90_epoch(); }
bool cat_cw_page_active(void) { return cw_page; }
void cat_cw_poll_set_active(bool active) { cw_page = active; }
bool cat_cancel_pending_freq_if(uint32_t freq_hz) { return false; }
int cat_band_stub_set(const char *csv) { return -1; }
esp_err_t cat_set_qmx_time(int hour, int min, int sec) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_query_qmx_time(int *out_hour, int *out_min, int *out_sec) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t cat_gps_tick_sync(int *out_hour, int *out_min, int *out_sec, int64_t *out_flip_us) { return ESP_ERR_NOT_SUPPORTED; }
#ifndef CONFIG_G90_TX
void cat_request_force_rx(void) {  }
bool cat_force_rx_pending(void) { return false; }
#endif
void cat_band_scan_restore_test(uint32_t pre_freq, char pre_mode_digit) {  }
