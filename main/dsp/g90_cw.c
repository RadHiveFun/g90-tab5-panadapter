// G90 CI-V doesn't carry decoded text. Feed the existing CW grid and QSO
// parser from J2, with all UI and log work kept off the FFT and USB tasks.
#include "g90_cw.h"
#include <math.h>

enum { WINDOW = 240 }; // 5 ms at 48 kHz

void g90_cw_reset(g90_cw_t *d, int hz)
{
    float phase = -6.28318530718f * hz / 48000.0f;
    *d = (g90_cw_t){ .cos_step=cosf(phase), .sin_step=sinf(phase), .re=1,
                      .unit=12, .code=1 };  // start at 20 WPM
}

static char key_state(g90_cw_t *d, bool down)
{
    // Binary Morse tree. Append zero for a dot and one for a dash.
    static const char tree[128] = {
        [2]='E','T','I','A','N','M','S','U','R','W','D','K','G','O',
        [16]='H','V','F', [20]='L', [22]='P','J','B','X','C','Y','Z','Q',
        [32]='5','4', [35]='3', [39]='2', [42]='+', [47]='1',
        [48]='6','=', '/', [56]='7', [60]='8', [62]='9','0',
        [76]='?', [85]='.', [97]='-', [115]=','
    };
    if (down != d->down) {
        if (!down && d->run >= 3) {
            bool dash = d->run >= 2 * d->unit;
            float dot = d->run / (dash ? 3.0f : 1.0f);
            if (d->run > 6*d->unit) {
                d->code = 1;  // continuous carrier
            } else {
                if (dot >= 4 && dot <= 48) d->unit += 0.3f * (dot - d->unit);
                d->code = d->code < 64 ? d->code*2 + dash : 127;
            }
        }
        d->down = down;
        d->run = 0;
    }
    if (d->run < 1000) d->run++;
    if (!down && d->code > 1 && d->run >= 2*d->unit) {
        char c = tree[d->code];
        d->code = 1;
        d->space_pending = true;
        return c ? c : '*';
    }
    if (!down && d->space_pending && d->run >= 5*d->unit) {
        d->space_pending = false;
        return ' ';
    }
    return 0;
}

char g90_cw_pair(g90_cw_t *d, float i, float q)
{
    d->sum_i += i*d->re - q*d->im;
    d->sum_q += i*d->im + q*d->re;
    d->power += i*i + q*q;
    float re = d->re*d->cos_step - d->im*d->sin_step;
    d->im = d->im*d->cos_step + d->re*d->sin_step;
    d->re = re;
    if (++d->samples < WINDOW) return 0;
    // Require coherent energy well above the broadband noise in one bin.
    float tone = (d->sum_i*d->sum_i + d->sum_q*d->sum_q) / WINDOW;
    d->peak = fmaxf(tone, d->peak*0.985f);
    bool down = tone > WINDOW && tone > 0.045f*d->power &&
                tone > d->peak*(d->down ? 0.08f : 0.18f);
    d->samples = 0;
    d->re = 1;
    d->im = d->power = d->sum_i = d->sum_q = 0;
    return key_state(d, down);
}

#ifdef ESP_PLATFORM
#include <stdatomic.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "cw_decode.h"
#include "cw_screen_view.h"
#include "storage/settings.h"
#include "ui.h"
#include "util/kx3_iq_map.h"

typedef struct { uint32_t epoch; int hz; char c; } decoded_t;
static QueueHandle_t decoded;
static atomic_int target;
static atomic_uint selected_epoch;

void g90_cw_init(void) { decoded = xQueueCreate(16, sizeof(decoded_t)); }
bool g90_cw_active(void) { return atomic_load(&target) != 0; }

void g90_cw_process(const float *iq, size_t count, uint32_t epoch, uint32_t drops)
{
    static g90_cw_t state;
    static int last;
    static uint32_t previous, lost;
    int hz = atomic_load(&target);
    if (!hz || epoch != atomic_load(&selected_epoch)) {
        last = 0;
        return;
    }
    if (hz != last || previous != epoch || lost != drops) {
        g90_cw_reset(&state, hz);
        last = hz;
        previous = epoch;
        lost = drops;
    }
    for (size_t i=0; i<count; ++i) {
        char c = g90_cw_pair(&state, iq[2*i], iq[2*i+1]);
        if (c) {
            decoded_t value = {epoch, hz, c};
            xQueueSend(decoded, &value, 0);
        }
    }
}

void g90_cw_follow(uint32_t epoch, const char *mode, bool ready, bool page)
{
    if (!decoded) return;
    int hz = 0;
    if (ready && !strncmp(mode, "CW", 2) && (page || settings_get_cw_decode_en()))
        hz = kx3_iq_dial_offset_hz(mode, ui_get_cw_pitch_hz(), ui_get_if_cal_hz());
    atomic_store(&selected_epoch, epoch);
    atomic_store(&target, hz);
    decoded_t value;
    while (xQueueReceive(decoded, &value, 0) == pdTRUE) {
        if (!hz || value.epoch != epoch || value.hz != hz) continue;
        cw_decode_feed_rx(&value.c, 1);
        if (page) cw_screen_feed_decoded(&value.c, 1);
    }
    if (hz) cw_decode_feed_rx("", 0);
}
#endif
