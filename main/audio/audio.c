// Feed the original Tab5 audio and DSP consumers from the verified G90 route.
#include "audio.h"
#include "g90_iq.h"
#include "receiver.h"
#include "dsp.h"
#include "iq_balance.h"
#include "ui.h"
#include "freertos/FreeRTOS.h"
#include "freertos/ringbuf.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include <stdatomic.h>
#include <string.h>

#define SAMPLE_RING_BYTES (128 * 1024)
static RingbufHandle_t s_ring;
static atomic_uint s_epoch, s_dropped_total, s_dial;
static atomic_bool s_flat_reset_pending;
static EXT_RAM_BSS_ATTR int16_t decoded[4096];

esp_err_t audio_init(void)
{
    s_ring = xRingbufferCreateWithCaps(SAMPLE_RING_BYTES, RINGBUF_TYPE_BYTEBUF,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_ring ? ESP_OK : ESP_ERR_NO_MEM;
}

uint32_t audio_g90_epoch(void) { return atomic_load(&s_epoch); }
void audio_note_dial_hz(uint32_t hz) { atomic_store(&s_dial, hz); }
uint32_t audio_dial_for_last_read(void) { return atomic_load(&s_dial); }

void audio_g90_reset(uint32_t epoch)
{
    // Only the USB producer may flush. A consumer already holding a chunk
    // discards its partial FFT when it sees the epoch change.
    size_t bytes;
    while (s_ring && xRingbufferGetCurFreeSize(s_ring) < SAMPLE_RING_BYTES) {
        void *item = xRingbufferReceive(s_ring, &bytes, 0);
        if (item) vRingbufferReturnItem(s_ring, item);
        // A FreeRTOS byte buffer allows only one outstanding read. If the
        // FFT task holds it, unread bytes may still follow. Wait for return
        // before publishing a new epoch, with the USB producer stopped.
        else vTaskDelay(1);
    }
    atomic_store(&s_epoch, epoch);
    iq_balance_reset();
    audio_note_dial_hz(0);
}

size_t audio_read_samples(int16_t *dst, size_t max_pairs, uint32_t timeout_ms)
{
    if (!s_ring || !dst || !max_pairs) return 0;
    size_t bytes;
    void *item = xRingbufferReceiveUpTo(s_ring, &bytes, pdMS_TO_TICKS(timeout_ms), max_pairs * 4);
    if (!item) return 0;
    memcpy(dst, item, bytes);
    vRingbufferReturnItem(s_ring, item);
    return bytes / 4;
}

void audio_push_pairs(const int16_t *iq, size_t pairs)
{
    if (s_ring && iq && pairs && !xRingbufferSend(s_ring, iq, pairs * 4, 0))
        atomic_fetch_add(&s_dropped_total, pairs);
}

bool audio_g90_push(const uint8_t *pcm, size_t bytes, uint32_t epoch)
{
    // IF2 and the receive ring both deliver complete four-byte stereo pairs.
    if (!s_ring || epoch != audio_g90_epoch() || !bytes || bytes % 4 ||
        bytes > sizeof(decoded)) return false;
    memcpy(decoded, pcm, bytes);
    for (size_t i = 0; i < bytes / 2; i += 2) {
        decoded[i+1] = g90_q(decoded[i+1]);
        iq_balance_apply(&decoded[i], &decoded[i+1]);
    }
    uint32_t before = audio_get_dropped_total();
    audio_push_pairs(decoded, bytes / 4);
    if (audio_get_dropped_total() != before) return false;
    // FT4/FT8 idle recovery requests a fresh spectrum floor. Returning false
    // here would close both USB streams and discard the live CAT session.
    if (atomic_exchange(&s_flat_reset_pending, false)) ui_flat_mode_reset();
    dsp_rxaudio_forward(decoded, bytes / 4);
    return true;
}

size_t audio_ring_backlog_pairs(void)
{
    if (!s_ring) return 0;
    size_t free_bytes = xRingbufferGetCurFreeSize(s_ring);
    return free_bytes < SAMPLE_RING_BYTES ? (SAMPLE_RING_BYTES - free_bytes) / 4 : 0;
}

uint32_t audio_get_dropped_total(void) { return atomic_load(&s_dropped_total); }
bool audio_uac_active(void) { return receiver_active(); }
uint32_t audio_rx_source_rate_hz(void)
{
    rx_frame_t f;
    return receiver_latest(&f) ? f.rate : 0;
}
bool audio_kx3_spur_compatible(void) { return false; }
void audio_request_reset(void) { atomic_store(&s_flat_reset_pending, true); }
void audio_reset_frame_alignment(void) { audio_request_reset(); }
void audio_usb_shutdown(void) { receiver_stop(); }

// Keep the original function signatures for local and browser callbacks.
#ifndef CONFIG_G90_TX
bool audio_tx_ready(void) { return false; }
bool audio_tx_hold_for_update(void) { return true; }
void audio_tx_release_update(void) {}
const char *audio_tx_unavailable_reason(void) { return "G90 receive-only build"; }
bool audio_tx_claim_playback(void) { return false; }
void audio_tx_release_playback(void) {}
int audio_tx_output_db(void) { return KX3_TX_OUTPUT_OFF_DB; }
esp_err_t audio_tx_set_output_db(int db) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t audio_tx_recall_output_db(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t audio_tx_write_frames(const int16_t *p, size_t n, uint32_t ms) { return ESP_ERR_NOT_SUPPORTED; }
#endif
bool audio_tx_test_start(void) { return false; }
bool audio_tx_test_active(void) { return false; }
bool audio_tx_keyed_test_start(void) { return false; }
bool audio_tx_keyed_test_active(void) { return false; }
bool audio_tx_keyed_test_start_duration(uint32_t seconds) { return false; }
void audio_tx_keyed_test_stop(void) {}
#ifndef CONFIG_G90_TX
bool audio_tx_usb_wait(const audio_tx_stream_t *s, bool audio, bool drain) { return false; }

bool audio_tx_digital_test_active(void) { return false; }
void audio_tx_digital_test_stats(audio_tx_digital_stats_t *out)
{
    if (out) *out = (audio_tx_digital_stats_t){0};
}
bool audio_tx_digital_run(audio_tx_digital_protocol_t p, const uint8_t *tones, size_t count,
                          float hz, const volatile bool *cancel) { return false; }
void audio_tx_digital_abort(void) {}
#endif
bool audio_tx_digital_test_start(audio_tx_digital_protocol_t p) { return false; }
