#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// Tune a complex 48 kHz stream to the same signed carrier as the audio filter.
// A decoder belongs to exactly one capture epoch and one tuning position.
typedef struct {
    float cos_step, sin_step, re, im, sum_i, sum_q, power, peak, unit;
    int samples, run, code;
    bool down, space_pending;
} g90_cw_t;
void g90_cw_reset(g90_cw_t *d, int hz);
char g90_cw_pair(g90_cw_t *d, float i, float q);

void g90_cw_init(void);
void g90_cw_process(const float *iq, size_t count, uint32_t epoch, uint32_t drops);
void g90_cw_follow(uint32_t epoch, const char *mode, bool ready, bool page);
bool g90_cw_active(void);
