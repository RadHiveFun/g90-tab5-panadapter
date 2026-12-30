// Included by receiver.c. Only its USB task can open IF1 or change DTR.
// Applications claim one stream, then explicitly commit after setup. Never
// retain a caller's STOP pointer or queue a key request across attachments.
#include "tx_band_guard.h"
#include "settings.h"
#include "feat/psk31_tx.h"

enum tx_phase { TX_IDLE, TX_OPEN, TX_WAIT, TX_COMMIT, TX_ON, TX_STOP };
static atomic_int phase;
static atomic_bool claimed, release_ok;
// Serialize permission edits, playback claims and OTA admission. A failed
// attempt to reserve OTA must never interrupt a producer already on air.
static atomic_bool level_lock, update_hold;
static atomic_uint armed, available, writers, progress_ms;
_Static_assert(KX3_TX_OUTPUT_MIN_DB >= G90_TX_MIN_DB &&
               KX3_TX_OUTPUT_MAX_DB <= G90_TX_MAX_DB &&
               KX3_TX_OUTPUT_MIN_DB <= KX3_TX_OUTPUT_MAX_DB,
               "Tab5 TX level range must fit the G90 ACC mixer");
// Manual Off clears permission only. The USB owner forgets the level on
// loss of playback or CAT readiness, even while permission is already off.
static atomic_int tx_db = KX3_TX_OUTPUT_MIN_DB;
static uac_host_device_handle_t playback;
static uint32_t tx_since;
static bool dtr_attempted;
static struct {
    uint32_t connection, dial, lo, hi;
    int db;
    uint8_t mode;
} burst;

static bool tx_busy(void) { return atomic_load(&phase) != TX_IDLE; }

bool audio_tx_hold_for_update(void)
{
    if (atomic_exchange(&level_lock, true)) return false;
    if (claimed || tx_busy()) {
        level_lock = false;
        return false;
    }
    // Keep the operator's level separate from temporary playback inhibition.
    // Off and connection loss can still clear permission during the upload.
    update_hold = true;
    return true;
}

void audio_tx_release_update(void)
{
    if (atomic_exchange(&update_hold, false)) level_lock = false;
}

int audio_tx_output_db(void)
{
    return armed && armed == token ? tx_db : KX3_TX_OUTPUT_OFF_DB;
}

bool audio_tx_ready(void)
{
    unsigned id = atomic_load(&armed);
    return !update_hold && id && id == available && id == token && id != failed && !stopping &&
           tx_db >= KX3_TX_OUTPUT_MIN_DB && tx_db <= KX3_TX_OUTPUT_MAX_DB;
}

const char *audio_tx_unavailable_reason(void)
{
    if (update_hold) return "TX paused for firmware update";
    unsigned id = atomic_load(&available);
    if (!id || id != token || id == failed || stopping || !cat_is_ready())
        return "Check G90 USB playback and CAT";
    if (armed != id) return "TX is off. Tap TX OFF or TX level + in G90 settings";
    return "G90 TX not ready";
}

static esp_err_t enable_tx_level(const int *requested_db)
{
    if (claimed || tx_busy()) return ESP_ERR_INVALID_STATE;
    rx_frame_t f;
    if (!receiver_latest(&f) || !f.connection ||
        f.connection != available || f.connection != token || f.ptt_sense ||
        f.dial.value[CIV_RXTX] || now_ms() >= f.dial.until[CIV_RXTX] ||
        cat_poll_is_paused() || !cat_is_ready()) return ESP_ERR_INVALID_STATE;
    if (atomic_exchange(&level_lock, true)) return ESP_ERR_INVALID_STATE;
    if (f.connection != available || f.connection != token || claimed || tx_busy()) {
        level_lock = false;
        return ESP_ERR_INVALID_STATE;
    }
    // Keep the stored gain in place for recall. Do not copy an old level
    // through the UI while the receiver might be changing connections.
    if (requested_db) tx_db = *requested_db;
    armed = f.connection;
    level_lock = false;
    return ESP_OK;
}

esp_err_t audio_tx_recall_output_db(void)
{
    return enable_tx_level(NULL);
}

esp_err_t audio_tx_set_output_db(int db)
{
    if (db == KX3_TX_OUTPUT_OFF_DB) {
        armed = 0;
        cat_request_force_rx();
        settings_set_wspr_tx_en(false);
        return ESP_OK;
    }
    if (db < KX3_TX_OUTPUT_MIN_DB || db > KX3_TX_OUTPUT_MAX_DB) return ESP_ERR_INVALID_ARG;
    return enable_tx_level(&db);
}

bool audio_tx_claim_playback(void)
{
    if (atomic_exchange(&level_lock, true)) return false;
    bool ok = audio_tx_ready() && !tx_busy() && !atomic_exchange(&claimed, true);
    level_lock = false;
    return ok;
}

void cat_request_force_rx(void)
{
    int prev = atomic_load(&phase);
    while (prev != TX_IDLE && prev != TX_STOP &&
           !atomic_compare_exchange_weak(&phase, &prev, TX_STOP)) {}
}

bool cat_force_rx_pending(void) { return phase == TX_STOP; }
bool cat_kx3_tx_bench_active(void) { return phase == TX_ON; }

esp_err_t cat_kx3_tx_bench_end(void)
{
    cat_request_force_rx();
    int64_t deadline = now_ms() + 1200;
    while (tx_busy() && now_ms() < deadline) sleep_ms(10);
    return !tx_busy() && release_ok ? ESP_OK : ESP_FAIL;
}

void audio_tx_release_playback(void)
{
    if (tx_busy()) (void)cat_kx3_tx_bench_end();
    claimed = false;
}

// Atomics publish the handle at TX_ON. Closing first moves to TX_STOP,
// then waits for bounded writes to drain before freeing the handle.
static uac_host_device_handle_t tx_acquire(void)
{
    atomic_fetch_add(&writers, 1);
    if (phase == TX_ON && audio_tx_ready()) return playback;
    atomic_fetch_sub(&writers, 1);
    return NULL;
}

esp_err_t g90_tx_window(unsigned *pending, bool previous)
{
    uac_host_device_handle_t out = tx_acquire();
    if (!out) return ESP_ERR_INVALID_STATE;
    esp_err_t err = uac_host_device_tx_window(out, pending, previous);
    atomic_fetch_sub(&writers, 1);
    if (err != ESP_OK) cat_request_force_rx();
    return err;
}

esp_err_t audio_tx_write_frames(const int16_t *pcm, size_t n, uint32_t ms)
{
    if (!pcm || !n || n > 480) return ESP_ERR_INVALID_ARG;
    uac_host_device_handle_t out = tx_acquire();
    if (!out) return ESP_ERR_INVALID_STATE;
    esp_err_t err = uac_host_device_write(out, (uint8_t *)pcm, n * 4,
                                         pdMS_TO_TICKS(ms > 50 ? 50 : ms));
    if (err == ESP_OK) progress_ms = (uint32_t)now_ms();
    else cat_request_force_rx();
    atomic_fetch_sub(&writers, 1);
    return err;
}

static esp_err_t start_over(uint32_t dial, uint32_t lo, uint32_t hi, uint8_t mode,
                           const volatile bool *active, const volatile bool *stop,
                           bool (*ready)(void))
{
    if (!claimed || !audio_tx_ready() || tx_busy() || settings_get_sim_mode_en() ||
        !dial || !lo || hi < lo || ((mode == 1 || mode == CIV_UD) ? lo <= dial : hi >= dial) ||
        !tx_band_guard_allows(lo, hi, "G90 ACC", NULL, 0)) return ESP_ERR_INVALID_STATE;
    burst.connection = armed;
    burst.dial = dial;
    burst.lo = lo;
    burst.hi = hi;
    burst.db = tx_db;
    burst.mode = mode;
    release_ok = false;
    phase = TX_OPEN;
    int64_t deadline = now_ms() + 850;
    while (now_ms() < deadline && audio_tx_ready() && tx_busy() &&
           !(active && !*active) && !(stop && *stop)) {
        if (phase == TX_ON) return ESP_OK;
        if (phase == TX_STOP) break;
        if (phase == TX_WAIT) {
            if (ready && !ready()) break;
            int expected = TX_WAIT;
            atomic_compare_exchange_strong(&phase, &expected, TX_COMMIT);
        }
        sleep_ms(5);
    }
    (void)cat_kx3_tx_bench_end();
    return ESP_ERR_INVALID_STATE;
}

esp_err_t cat_kx3_tx_pcm_begin(uint32_t dial, uint32_t lo, uint32_t hi, bool bench,
                              const volatile bool *active, const volatile bool *cancel)
{
    if (bench || !active || !*active) return ESP_ERR_INVALID_ARG;
    rx_frame_t f;
    if (!receiver_latest(&f)) return ESP_ERR_INVALID_STATE;
    return start_over(dial, lo, hi, f.dial.vfo_mode ? CIV_UD : 1, active, cancel, NULL);
}

esp_err_t cat_g90_media_data_begin(uint32_t dial, uint32_t lo, uint32_t hi, bool lower,
                                   const volatile bool *stop)
{
    if (!stop || *stop) return ESP_ERR_INVALID_ARG;
    if (!(lower ? cat_kx3_afsk_a() : cat_kx3_data_a_fresh())) return ESP_ERR_INVALID_STATE;
    rx_frame_t f;
    if (!receiver_latest(&f)) return ESP_ERR_INVALID_STATE;
    const uint8_t mode = lower ? (f.dial.vfo_mode ? CIV_LD : 0) : (f.dial.vfo_mode ? CIV_UD : 1);
    return start_over(dial, lo, hi, mode, NULL, stop, NULL);
}

esp_err_t cat_kx3_voice_begin(uint32_t dial, uint32_t lo, uint32_t hi, const volatile bool *stop)
{
    if (!stop || *stop) return ESP_ERR_INVALID_ARG;
    return start_over(dial, lo, hi, lo > dial, NULL, stop, NULL);
}

bool cat_kx3_rtty_dial_valid(uint32_t dial)
{
    // A negative offset with an unreadable magnitude is still active.
    rx_frame_t f;
    if (!receiver_latest(&f) || (f.dial.until[CIV_RIT_ON] > now_ms() &&
                                f.dial.value[CIV_RIT_ON])) return false;
    return dial && cat_get_frequency() == dial && cat_kx3_afsk_a() && !cat_get_rit_hz();
}

esp_err_t cat_kx3_rtty_begin(uint32_t lo, uint32_t hi, bool (*ready)(void))
{
    if (!ready || !ready()) return ESP_ERR_INVALID_STATE;
    rx_frame_t f;
    if (!receiver_latest(&f)) return ESP_ERR_INVALID_STATE;
    return start_over(cat_get_frequency(), lo, hi, f.dial.vfo_mode ? CIV_LD : 0, NULL, NULL, ready);
}

esp_err_t cat_kx3_tx_bench_stream_heartbeat(void)
{
    return phase == TX_ON && audio_tx_ready() ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t cat_kx3_media_heartbeat(uint32_t dial, char ssb)
{
    rx_frame_t f;
    if (!receiver_latest(&f) || dial != cat_get_frequency() || f.dial.mode != burst.mode ||
        (ssb == '1') != (burst.mode == 0 || burst.mode == CIV_LD)) return ESP_ERR_INVALID_STATE;
    return cat_kx3_tx_bench_stream_heartbeat();
}

esp_err_t cat_kx3_rtty_heartbeat(uint32_t dial)
{
    return cat_kx3_media_heartbeat(dial, '1');
}

// Below this line only the USB owner runs. CAT remains live during playback.
static bool open_output(void)
{
    const uac_host_device_config_t config = {
        .addr = bound.address, .iface_num = G90_TX_IF, .buffer_size = 32768,
        .callback = audio_event, .callback_arg = (void *)(uintptr_t)burst.connection,
    };
    uac_host_dev_info_t info;
    uac_host_dev_alt_param_t alt;
    const uac_host_stream_config_t stream = {
        .channels = 2, .bit_resolution = 16, .sample_freq = G90_SAMPLE_RATE,
    };
    int16_t db;
    if (!attached() || !check_keys("TX prepare") ||
        uac_host_device_open(&config, &playback) != ESP_OK ||
        uac_host_get_device_info(playback, &info) != ESP_OK ||
        info.addr != bound.address || info.type != UAC_STREAM_TX ||
        info.iface_num != G90_TX_IF || info.iface_alt_num != 1 ||
        !g90_match(info.VID, info.PID, CONFIG_G90_VID, CONFIG_G90_PID) ||
        uac_host_get_device_alt_param(playback, 1, &alt) != ESP_OK ||
        alt.format != 1 || alt.channels != 2 || alt.bit_resolution != 16 ||
        alt.sample_freq[0] != G90_SAMPLE_RATE ||
        uac_host_device_start(playback, &stream) != ESP_OK ||
        uac_host_device_set_mute(playback, true) != ESP_OK ||
        uac_host_device_set_volume_db(playback, burst.db * 256) != ESP_OK ||
        uac_host_device_get_volume_db(playback, &db) != ESP_OK || db != burst.db * 256 ||
        uac_host_device_tx_begin(playback) != ESP_OK || phase != TX_OPEN ||
        uac_host_device_set_mute(playback, false) != ESP_OK) return false;
    link.output = G90_PREPARED;
    return g90_confirm(&link, true);
}

static bool close_output(void)
{
    phase = TX_STOP;
    bool released = !dtr_attempted;
    // Release on the original CDC handle even if the last SET timed out,
    // the attachment is now ambiguous, or a USB callback invalidated it.
    for (int i = 0; i < 3 && !released && cdc; ++i)
        released = cdc_acm_host_set_control_line_state(cdc, false, false) == ESP_OK;
    while (writers) sleep_ms(1);
    if (playback) {
        if (attached()) (void)uac_host_device_set_mute(playback, true);
        if (uac_host_device_close(playback) != ESP_OK) released = false;
        playback = NULL;
    }
    link.output = G90_IDLE;
    release_ok = released && attached() && g90_confirm(&link, true) &&
                 !link.ptt_sense && check_keys("TX released");
    if (!release_ok) {
        armed = 0;
        tx_db = KX3_TX_OUTPUT_MIN_DB;
        settings_set_wspr_tx_en(false);
        if (dtr_attempted && cdc) {
            (void)cdc_acm_host_set_control_line_state(cdc, false, false);
            key_fault = bound.attachment;
        }
        ESP_LOGE(TAG, "PTT release or USB audio idle unconfirmed");
    }
    dtr_attempted = false;
    phase = TX_IDLE;
    return release_ok;
}

// The G90 USB owner replaces the KX3 UAC connection callback. Announce
// playback to the shared encoders without opening IF1, arming or keying.
static void publish_playback(unsigned connection)
{
    if (connection == atomic_load(&available)) return;
    available = 0;
    tx_db = KX3_TX_OUTPUT_MIN_DB;
    if (connection) {
        psk31_tx_iface(bound.address, G90_TX_IF);
        ESP_LOGI(TAG, "G90 media playback registered addr=%u iface=%u",
                 (unsigned)bound.address, (unsigned)G90_TX_IF);
        available = connection;
    } else {
        psk31_tx_iface(0, 0);
    }
}

static void tx_disconnect(void)
{
    publish_playback(0);
    if (atomic_exchange(&armed, 0)) settings_set_wspr_tx_en(false);
    if (tx_busy() || playback || dtr_attempted) (void)close_output();
}

static bool tx_stream_stalled(void)
{
    // The audio task can complete a write after tx_service sampled its clock.
    // Read the progress timestamp first, then sample the same millisecond clock.
    // The unsigned subtraction also works when the 32-bit clock wraps.
    const uint32_t last = atomic_load(&progress_ms);
    const uint32_t elapsed = (uint32_t)now_ms() - last;
    // If a write finished during this check, the old timestamp is obsolete.
    return elapsed > 500u && atomic_load(&progress_ms) == last;
}

static bool tx_service(void)
{
    const unsigned need = G90_CAP_STATS | G90_CAP_PLAYBACK | G90_CAP_LINES;
    int64_t now = now_ms();
    bool fresh = (link.capabilities & need) == need && link.streaming &&
                 now < cat.dial.freq_until && now < cat.dial.mode_until &&
                 now < cat.dial.until[CIV_RXTX] && !cat_poll_is_paused();
    publish_playback(fresh ? atomic_load(&token) : 0);
    if (!fresh && atomic_exchange(&armed, 0)) settings_set_wspr_tx_en(false);
    int state = phase;
    if (state == TX_IDLE) return true;
    if (state == TX_STOP) return close_output();
    const char *reason = NULL;
    if (!fresh) reason = "CAT or playback unavailable";
    else if (!audio_tx_ready() || !claimed || token != burst.connection || !attached())
        reason = "USB connection or playback permission changed";
    else if (cat.dial.hz != burst.dial || cat.dial.mode != burst.mode || cat.result == TUNE_WAIT)
        reason = "dial, mode or tuning changed";
    else if (settings_get_sim_mode_en()) reason = "simulation enabled";
    else if (state != TX_ON && (link.ptt_sense || cat.dial.value[CIV_RXTX]))
        reason = "PTT active before keying";
    else if (state != TX_OPEN && (uint32_t)now - tx_since > (state == TX_ON ? 180000u : 750u))
        reason = state == TX_ON ? "transmission duration limit" : "setup timeout";
    else if (state == TX_ON && tx_stream_stalled()) reason = "no audio progress for 500 ms";
    if (reason) {
        armed = 0;
        tx_db = KX3_TX_OUTPUT_MIN_DB;
        settings_set_wspr_tx_en(false);
        bool released = close_output();
        ESP_LOGW(TAG, "G90 TX stopped: %s", reason);
        return released;
    }
    if (state == TX_OPEN) {
        tx_since = (uint32_t)now;
        if (!open_output()) return close_output();
        atomic_compare_exchange_strong(&phase, &state, TX_WAIT);
    } else if (state == TX_COMMIT) {
        if (!tx_band_guard_allows(burst.lo, burst.hi, "G90 ACC", NULL, 0) ||
            !g90_confirm(&link, true) || phase != TX_COMMIT) return close_output();
        dtr_attempted = true;
        if (cdc_acm_host_set_control_line_state(cdc, true, false) != ESP_OK)
            return close_output();
        link.output = G90_KEYED;
        if (!g90_confirm(&link, true) || !key_counts("TX asserted", 1))
            return close_output();
        tx_since = (uint32_t)now_ms();
        progress_ms = tx_since;
        if (!atomic_compare_exchange_strong(&phase, &state, TX_ON)) return close_output();
    }
    return true;
}
