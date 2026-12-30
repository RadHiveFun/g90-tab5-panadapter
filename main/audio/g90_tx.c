// Use the original Tab5 PCM synthesis and transfer pacing. The G90 USB
// owner validates and keys the current session before accepting any audio.
#include "audio.h"
#ifdef CONFIG_G90_TX
#include "util/kx3_tx_quiet.h"
#include "kx3_tx_pcm.h"
#include "g90_tx_levels.h"
#include "cat.h"
#include "receiver.h"
#include "ft8/constants.h"
#include "wspr_fano.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <string.h>

static const char *TAG = "g90-tx";
static audio_tx_digital_stats_t s_stats;
static volatile bool s_running;
static atomic_bool s_ftx_pcm_active;

bool kx3_tx_quiet_active(void) { return atomic_load(&s_ftx_pcm_active); }
bool audio_tx_digital_test_active(void) { return s_running; }
void audio_tx_digital_test_stats(audio_tx_digital_stats_t *out)
{
    if (out) *out = s_stats;
}
void audio_tx_digital_abort(void)
{
    if (s_running) {
        s_running = false;
        cat_request_force_rx();
    }
}

static bool digital_pcm_protocol(audio_tx_digital_protocol_t protocol,
                                  kx3_tx_pcm_protocol_t *pcm, const char **name)
{
    switch (protocol) {
    case AUDIO_TX_DIGITAL_FT8: *pcm = KX3_TX_PCM_FT8; *name = "FT8"; break;
    case AUDIO_TX_DIGITAL_FT4: *pcm = KX3_TX_PCM_FT4; *name = "FT4"; break;
    case AUDIO_TX_DIGITAL_WSPR: *pcm = KX3_TX_PCM_WSPR; *name = "WSPR"; break;
    case AUDIO_TX_DIGITAL_JS8: *pcm = KX3_TX_PCM_JS8; *name = "JS8 Normal"; break;
    case AUDIO_TX_DIGITAL_JS8_FAST: *pcm = KX3_TX_PCM_JS8_FAST; *name = "JS8 Fast"; break;
    case AUDIO_TX_DIGITAL_JS8_TURBO: *pcm = KX3_TX_PCM_JS8_TURBO; *name = "JS8 Turbo"; break;
    case AUDIO_TX_DIGITAL_JS8_SLOW: *pcm = KX3_TX_PCM_JS8_SLOW; *name = "JS8 Slow"; break;
    default: return false;
    }
    return true;
}

/* One full-speed OUT transfer is four 10 ms writes. Keep at most three
 * transfers in flight, counting the one playing. Only wait at transfer
 * boundaries and never hold a driver lock between polls. */
#if defined(ESP_PLATFORM) && (CONFIG_UAC_NUM_PACKETS_PER_URB != 40 || CONFIG_UAC_NUM_ISOC_URBS < 3)
#error KX3 USB playback requires 40 packets per transfer and at least three transfers
#endif
bool audio_tx_usb_wait(const audio_tx_stream_t *stream, bool expect_audio, bool drain)
{
    audio_tx_digital_stats_t *stats = stream->stats;
    const int64_t deadline = esp_timer_get_time() + (drain ? 180000 : 60000);
    for (;;) {
        if (!stream->running(stream->context)) return false;
        unsigned pending;
        esp_err_t err = g90_tx_window(&pending, expect_audio);
        if (err != ESP_OK) break;
        if (stats && pending > stats->peak_pending)
            stats->peak_pending = pending;
        if (expect_audio && !pending) {
            // The preceding tone finished before its successor was ready.
            // Never restart the isochronous pipe halfway through a message.
            if (stats) stats->queue_empty++;
            break;
        }
        if (drain ? pending == 0 : pending < 3)
            return stream->running(stream->context);
        if (esp_timer_get_time() >= deadline) break;
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (stats) stats->write_errors++;
    return false;
}

static bool ftx_stream_running(const volatile void *context)
{
    const volatile bool *cancel = context;
    return s_running && !(cancel && *cancel);
}

static bool audio_tx_digital_run_impl(audio_tx_digital_protocol_t protocol,
                                      const uint8_t *tones, size_t tone_count,
                                      float base_hz,
                                      const volatile bool *cancel)
{
    const char *name;
    kx3_tx_pcm_protocol_t pcm_protocol;
    if (!digital_pcm_protocol(protocol, &pcm_protocol, &name)) return false;
    const size_t pulse_count =
        kx3_tx_pcm_workspace_floats(pcm_protocol, KX3_AUDIO_SAMPLE_RATE);
    float *pulse = pulse_count ? heap_caps_malloc(pulse_count * sizeof(float),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL;
    static int16_t pcm[480 * 2];
    static int16_t silence[480 * 2];
    memset(silence, 0, sizeof(silence));
    bool keyed = false;
    const audio_tx_stream_t stream = {
        .running = ftx_stream_running, .context = cancel, .stats = &s_stats
    };
    unsigned saved_priority = 0;
    int64_t last_submit_us = 0;

    kx3_tx_pcm_t synth;
    if ((pulse_count && !pulse) || !kx3_tx_pcm_init(&synth, pcm_protocol, tones,
                                    tone_count, base_hz, G90_DIGITAL_PCM_PEAK,
                                    KX3_AUDIO_SAMPLE_RATE, pulse, pulse_count)) {
        ESP_LOGE(TAG, "G90 %s PCM could not allocate/init generator", name);
        goto done;
    }
    s_stats.total_frames = synth.total_frames;
    /* STOP may arrive while allocating or initializing the pulse workspace. */
    if (!s_running || (cancel && *cancel)) goto done;

    ESP_LOGI(TAG, "G90 %s %.1f Hz ACC %d dB", name, (double)base_hz, audio_tx_output_db());
    const uint32_t dial = cat_get_frequency();
    const uint32_t rf_lo = dial + (uint32_t)floorf(base_hz);
    const uint32_t rf_hi = dial + (uint32_t)ceilf(base_hz +
        synth.max_tone * (float)KX3_AUDIO_SAMPLE_RATE / synth.samples_per_symbol);
    atomic_store(&s_ftx_pcm_active, true);
    esp_err_t begin_err = cat_kx3_tx_pcm_begin(dial, rf_lo, rf_hi, false,
                                               &s_running, cancel);
    if (begin_err != ESP_OK) {
        if (begin_err != ESP_ERR_INVALID_STATE) s_stats.watchdog_errors++;
        goto done;
    }
    keyed = true;
    {
        saved_priority = uxTaskPriorityGet(NULL);
        if (saved_priority < 4) vTaskPrioritySet(NULL, 4);
    }

    TickType_t wake = xTaskGetTickCount();
    int64_t target_us = esp_timer_get_time();
    while (!kx3_tx_pcm_done(&synth) && s_running &&
           !(cancel && *cancel)) {
        size_t frames = kx3_tx_pcm_render(&synth, pcm, 480);
        if (frames == 0) break;
        const bool submit = audio_tx_submits_transfer(s_stats.blocks_sent);
        if (submit && !audio_tx_usb_wait(&stream, s_stats.blocks_sent >= 4, false))
            goto done;
        if (!s_running || (cancel && *cancel)) goto done;
        int64_t now = esp_timer_get_time();
        if (now > target_us + 3000) s_stats.late_blocks++;
        if (now - target_us > s_stats.max_late_us)
            s_stats.max_late_us = (uint32_t)(now - target_us);
        // WSPR ends mid-block. Keep the USB transfer cadence and count
        // only synthesized frames as message data.
        if (frames < 480) memset(pcm + 2 * frames, 0, (480 - frames) * 4);
        esp_err_t err = audio_tx_write_frames(pcm, 480, 10);
        if (err != ESP_OK) {
            s_stats.write_errors++;
            ESP_LOGE(TAG, "G90 %s PCM write stopped at frame %" PRIu32
                          ": 0x%x (%s)",
                     name, s_stats.frames_sent,
                     err, esp_err_to_name(err));
            // A failed stream cannot carry the normal silence tail. Return
            // to receive immediately and report this write failure once.
            goto done;
        }
        s_stats.frames_sent += (uint32_t)frames;
        s_stats.blocks_sent++;
        if (submit) {
            int64_t sent = esp_timer_get_time();
            if (last_submit_us && sent - last_submit_us > s_stats.max_submit_gap_us)
                s_stats.max_submit_gap_us = (uint32_t)(sent - last_submit_us);
            last_submit_us = sent;
        }
        if (!s_running || (cancel && *cancel)) goto done;

        if ((s_stats.blocks_sent % 50U) == 0U &&
            cat_kx3_tx_bench_stream_heartbeat() != ESP_OK) {
            s_stats.watchdog_errors++;
            goto done;
        }
        const unsigned gap = audio_tx_pacing_ms(s_stats.blocks_sent);
        if (!gap) continue;
        target_us += (int64_t)frames * 1000000LL / KX3_AUDIO_SAMPLE_RATE + ((int)gap - 10) * 1000;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(gap));
    }

    if ((!s_running || (cancel && *cancel) || !kx3_tx_pcm_done(&synth)))
        goto done;
    // Send the silence tail under the same PTT and progress guards.
    if (cat_kx3_tx_bench_stream_heartbeat() != ESP_OK) {
        s_stats.watchdog_errors++;
        goto done;
    }
    // JS8 Fast and Turbo leave two or three 10 ms blocks in the last
    // transfer. Finish it under the same continuity guard as the tones,
    // then queue five whole silence transfers. Padding is never message data.
    const unsigned pad = audio_tx_pad_blocks(s_stats.blocks_sent);
    for (unsigned block = 0; block < pad + 20 && cat_kx3_tx_bench_active(); ++block) {
        if (!s_running || (cancel && *cancel)) goto done;
        const bool submit = audio_tx_submits_transfer(s_stats.blocks_sent + block);
        if (submit && !audio_tx_usb_wait(&stream, block < pad, false)) goto done;
        if (audio_tx_write_frames(silence, 480, 10) != ESP_OK) {
            s_stats.write_errors++;
            goto done;
        }
        if (submit && block < pad) {
            const int64_t gap_us = esp_timer_get_time() - last_submit_us;
            if (gap_us > s_stats.max_submit_gap_us)
                s_stats.max_submit_gap_us = (uint32_t)gap_us;
        }
        if (!s_running || (cancel && *cancel)) goto done;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!audio_tx_usb_wait(&stream, false, true)) goto done;

done:
    if (keyed && cat_kx3_tx_bench_end() != ESP_OK) {
        s_stats.rx_unconfirmed = true;
        ESP_LOGE(TAG, "G90 %s: receive confirmation pending", name);
    }
    {
        if (keyed && saved_priority < 4) vTaskPrioritySet(NULL, saved_priority);
        atomic_store(&s_ftx_pcm_active, false);
        ESP_LOGI(TAG, "G90 %s OUT peak_pending=%" PRIu32 " empty=%" PRIu32
                      " max_late_us=%" PRIu32 " max_submit_gap_us=%" PRIu32,
                 name, s_stats.peak_pending, s_stats.queue_empty,
                 s_stats.max_late_us, s_stats.max_submit_gap_us);
    }
    if (pulse) heap_caps_free(pulse);
    bool complete = keyed && !s_stats.rx_unconfirmed &&
                    s_running && !(cancel && *cancel) &&
                    s_stats.total_frames > 0 &&
                    s_stats.frames_sent ==
                        s_stats.total_frames &&
                    s_stats.write_errors == 0 &&
                    s_stats.watchdog_errors == 0;
    s_stats.active = false;
    s_running = false;
    audio_tx_release_playback();
    ESP_LOGI(TAG, "G90 %s PCM ended: frames=%" PRIu32 "/%" PRIu32
                  " blocks=%" PRIu32 " late=%" PRIu32 " write=%" PRIu32
                  " watchdog=%" PRIu32 "; RX requested",
             name, s_stats.frames_sent,
             s_stats.total_frames, s_stats.blocks_sent,
             s_stats.late_blocks, s_stats.write_errors,
             s_stats.watchdog_errors);
    return complete;
}

bool audio_tx_digital_run(audio_tx_digital_protocol_t protocol,
                          const uint8_t *tones, size_t tone_count,
                          float base_hz, const volatile bool *cancel)
{
    const size_t expected = protocol == AUDIO_TX_DIGITAL_WSPR ? WSPR_NSYM :
        (protocol == AUDIO_TX_DIGITAL_FT4 ? FT4_NN : FT8_NN);
    kx3_tx_pcm_protocol_t pcm_protocol;
    const char *name;
    if (!digital_pcm_protocol(protocol, &pcm_protocol, &name) ||
        (cancel && *cancel) || !tones || tone_count != expected || !isfinite(base_hz) ||
        base_hz < 100.0f || base_hz > 2800.0f ||
        !audio_tx_ready() || !cat_is_ready() || s_running ||
        cat_kx3_tx_bench_active()) return false;

    if (!audio_tx_claim_playback()) return false;
    memset(&s_stats, 0, sizeof(s_stats));
    s_stats.active = true;
    s_stats.protocol = protocol;
    s_running = true;
    return audio_tx_digital_run_impl(protocol, tones, tone_count, base_hz, cancel);
}

#endif
