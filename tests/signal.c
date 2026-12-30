// Portable host harness for J2 orientation and the original waterfall.
// KissFFT substitutes for target ESP-DSP. The renderer and pan mapping are real.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fft/kiss_fft.h"
#include "ft8/encode.h"
#include "ft8/message.h"
#include "common/monitor.h"
#include "filter.h"
#include "pan_view.h"
#include "g90_iq.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NO_MEM 1
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define EXT_RAM_BSS_ATTR
#define DISPLAY_H_RES 1280
#define heap_caps_malloc(n, flags) malloc(n)
#include "dsp.h"

static float ui_get_zoom_factor(void) { return 1; }
static int ui_get_if_bin_shift(int bins) { return 0; }
static int ui_get_pan_offset_bins(void) { return 0; }
static int ui_get_pan_offset_hz(void) { return 0; }
static int ui_spec_x0(void) { return 0; }
const float *dsp_get_zoom_spectrum(void) { return NULL; }
float dsp_get_zoom_residual(void) { return 1; }
int dsp_get_zoom_decim(void) { return 1; }
static uint16_t row[DISPLAY_H_RES];
static void ui_push_waterfall_row(const uint8_t *r) { memcpy(row, r, sizeof(row)); }
static bool ui_pan_view_current_disp(pan_view_cfg_t *c, pan_view_t *v, int n)
{
    *c = (pan_view_cfg_t){.sample_rate_hz = DSP_SAMPLE_RATE_HZ, .n_bins = n,
        .screen_w = DISPLAY_H_RES, .dial_hz = 14074000, .if_offset_hz = 0, .zoom = 1};
    pan_view_resolve(c, PAN_VIEW_CENTRE, v);
    return true;
}
#include "../main/render/render_waterfall.c"

static void carrier(int sign)
{
    kiss_fft_cpx in[DSP_FFT_SIZE], out[DSP_FFT_SIZE];
    for (int i = 0; i < DSP_FFT_SIZE; i++) {
        double a = sign * 2 * M_PI * i / 32;
        in[i].r = lround(16384*cos(a));
        in[i].i = g90_q(-lround(16384*sin(a)));
    }
    kiss_fft_cfg fft = kiss_fft_alloc(DSP_FFT_SIZE, 0, NULL, NULL);
    assert(fft);
    kiss_fft(fft, in, out);
    free(fft);
    float db[DSP_FFT_SIZE];
    int peak = 0;
    for (int k = 0; k < DSP_FFT_SIZE; k++) {
        db[k] = fmaxf(-130, 20*log10f(1 + hypotf(out[k].r, out[k].i)) - 189);
        if (db[k] > db[peak]) peak = k;
    }
    assert(peak == (DSP_FFT_SIZE + sign*32) % DSP_FFT_SIZE);
    int x = 640 + sign*40;
    render_waterfall_tick(db, DSP_FFT_SIZE);
    assert(row[x] == s_lut[255] && row[DISPLAY_H_RES-x] != s_lut[255]);
}

enum { FT8_RATE = 12000 };
typedef struct { unsigned count; char first[64]; } ft8_result_t;
enum { SLOT = FT8_RATE * 15, CANDIDATES = 140 };

// Same monitor settings and CRC check as the adapter's Mac slot replay.
bool ft8_decode_slot(const float *samples, ft8_result_t *result)
{
    const monitor_config_t cfg = { .f_min = 100, .f_max = 3500, .sample_rate = FT8_RATE,
        .time_osr = 2, .freq_osr = 2, .protocol = FTX_PROTOCOL_FT8 };
    monitor_t m = {0};
    monitor_init(&m, &cfg);
    if (!monitor_alloc_ok(&m)) {
        monitor_free(&m);
        return false;
    }
    for (int pos = 0; pos + m.block_size <= SLOT; pos += m.block_size)
        monitor_process(&m, samples + pos);
    static ftx_candidate_t choices[CANDIDATES];
    static ftx_message_t unique[CANDIDATES];
    int n = ftx_find_candidates(&m.wf, CANDIDATES, choices, 10);
    result->count = 0;
    result->first[0] = 0;
    for (int i = 0; i < n; i++) {
        ftx_message_t msg = {0};
        ftx_decode_status_t status = {0};
        if (!ftx_decode_candidate(&m.wf, choices+i, 25, &msg, &status) ||
            status.crc_extracted != status.crc_calculated) continue;
        unsigned j = 0;
        while (j < result->count && memcmp(unique[j].payload, msg.payload, sizeof(msg.payload))) j++;
        if (j != result->count) continue;
        unique[result->count++] = msg;
        char text[64];
        ftx_message_offsets_t offsets;
        if (!result->first[0] && ftx_message_decode(&msg, NULL, text, &offsets) == FTX_MESSAGE_RC_OK)
            snprintf(result->first, sizeof(result->first), "%s", text);
    }
    monitor_free(&m);
    return true;
}

static void ft8(void)
{
    ftx_message_t m = {0};
    const char *expected = "CQ K1ABC FN42";
    assert(ftx_message_encode(&m, NULL, expected) == FTX_MESSAGE_RC_OK);
    uint8_t tones[79];
    ft8_encode(m.payload, tones);
    static float slot[FT8_RATE*15];
    float delay[32] = {0};
    double phase = 0;
    unsigned used = 0;
    for (int i = 0; i < 15*48000; ++i) {
        int16_t pair[] = {126, -241};
        if (i >= 24000 && i < 24000 + 79*7680) {
            int symbol = (i-24000)/7680;
            phase += 2*M_PI*(1200 + 6.25*tones[symbol])/48000;
            pair[0] += lround(1200*cos(phase));
            pair[1] -= lround(1200*sin(phase));
        }
        // The application's zero-IF FT8 path decimates the I channel by four.
        delay[i & 31] = pair[0];
        if ((i & 3) == 3) {
            float value = 0;
            for (int j = 0; j < 31; j++) value += delay[(i-j)&31]*s_ft8_lpf_taps[j];
            slot[used++] = value / 32768.0f;
        }
    }
    assert(used == 180000);
    ft8_result_t result;
    assert(ft8_decode_slot(slot, &result));
    assert(result.count >= 1 && !strcmp(result.first, expected));
    printf("PASS  720000 synthetic J2 pairs -> 180000 audio samples -> FT8 CRC and payload '%s'\n", result.first);
}

int main(void)
{
    assert(render_waterfall_init() == ESP_OK);
    assert(g90_q(INT16_MIN) == INT16_MAX);
    carrier(1);
    carrier(-1);
    puts("PASS  synthetic +/-1500 Hz carriers, FFT bins, native pan mapping and RGB565 waterfall");
    ft8();
}
