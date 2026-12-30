/* Replay an FT8 -> WSPR transition with fragmented PSRAM, including the
 * decoder's real scratch sizes, one interrupted allocation and two windows. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
typedef int esp_err_t;
#include "dsp.h"
enum { ESP_OK, ESP_ERR_INVALID_ARG, ESP_ERR_TIMEOUT };
#define ESP_LOGI(...)
#define ESP_LOGD(...)
#define ESP_LOGW(...)
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
static uint32_t s_gapfill_total, s_capture_epoch, epoch;
static uint32_t audio_g90_epoch(void) { return epoch; }
static int64_t esp_timer_get_time(void) { return 1000; }

/* One possible layout with the measured 9147 KiB free and 2624 KiB largest
 * block after the old float allocation. Each test visit starts a fresh heap. */
static const size_t layout[] = {5760000, 2624*1024, 2624*1024, 2500*1024, 1399*1024};
static size_t holes[sizeof(layout)/sizeof(layout[0])];
static int allocations, fail_at;
static void *heap_caps_malloc(size_t n, unsigned caps)
{
    assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (++allocations == fail_at) return NULL;
    for (size_t i = 0; i < sizeof(holes)/sizeof(holes[0]); ++i) {
        if (holes[i] < n) continue;
        holes[i] -= n;
        return malloc(n);
    }
    return NULL;
}

#define malloc(n) heap_caps_malloc((n), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#include "wspr_decode.c"
#undef malloc
#include "wspr_capture.inc"

static float sample(unsigned i) { return (float)i * 0.125f - 8192.25f; }
static void produce(unsigned start, unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        s_ft8_pre[s_pre_head++ % FT8_PRE_CAP] = sample(start + i);
}

static void capture(float **pages, unsigned filled)
{
    s_pre_head = FT8_PRE_CAP - 33001;
    unsigned n = 70001;
    produce(0, n);  /* Backfill straddles both a page boundary and ring wrap. */
    assert(dsp_ft8_capture_begin_seg(pages, CAP_SEG_SHIFT, CAP_SAMPLES, n) == ESP_OK);
    while (n < filled) {
        unsigned add = filled - n;
        if (add > 70003) add = 70003;
        produce(n, add);
        n += add;
        assert(dsp_ft8_capture_progress() == (int)n);
    }
    assert(dsp_ft8_capture_finish(0) == ESP_OK);
    for (unsigned i = 0; i < CAP_SAMPLES; ++i)
        assert(CAP_AT(pages, i) == (i < filled ? sample(i) : 0.f));
}

int main(void)
{
    memcpy(holes, layout, sizeof(layout));
    unsigned caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    void *old = heap_caps_malloc(CAP_SAMPLES * sizeof(float), caps);
    assert(old && !heap_caps_malloc(CAP_SAMPLES * sizeof(int16_t), caps));
    free(old);
    s_ft8_pre = malloc(FT8_PRE_CAP * sizeof(float));
    for (int visit = 0; visit < 2; ++visit) {
        memcpy(holes, layout, sizeof(layout));
        float **pages = s_cap;
        fail_at = allocations + 12;
        assert(!rx_buffers_alloc() && pages[0]);
        assert(dsp_ft8_capture_begin_seg(pages, CAP_SEG_SHIFT, CAP_SAMPLES, 0) == ESP_ERR_INVALID_ARG);
        if (visit) {
            float *first = pages[0];
            assert(rx_buffers_alloc() && pages[0] == first);
            capture(pages, CAP_SAMPLES);
            capture(pages, CAP_SAMPLES - CAP_SEG_LEN - 51);
            assert(dsp_ft8_capture_begin_seg(pages, CAP_SEG_SHIFT, CAP_SAMPLES, 200) == ESP_OK);
            produce(0, 300);
            ++epoch;
            assert(dsp_ft8_capture_finish(0) == ESP_ERR_TIMEOUT);
        }
        cap_free();
        free(s_pcm[0]);
        s_pcm[0] = NULL;
        wspr_decode_scratch_deinit();
    }
    float *ft8 = malloc(FT8_PRE_CAP * sizeof(float));
    assert(dsp_ft8_capture_begin(ft8, FT8_PRE_CAP, 0) == ESP_OK);
    produce(0, FT8_PRE_CAP);
    assert(dsp_ft8_capture_finish(0) == ESP_OK);
    for (unsigned i = 0; i < FT8_PRE_CAP; ++i) assert(ft8[i] == sample(i));
    free(ft8);
    free(s_ft8_pre);
    puts("PASS WSPR fragmented heap, partial allocation, retry, full and padded capture, link loss and return to FT8");
}
