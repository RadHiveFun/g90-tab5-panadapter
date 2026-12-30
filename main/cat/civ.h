#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// Field IDs are internal. Only the codec below may build a CI-V packet.
enum { CIV_FREQ = 3, CIV_MODE = 4, CIV_SMETER, CIV_RXTX, CIV_AF, CIV_RF,
       CIV_PRE, CIV_ATT, CIV_AGC, CIV_NB, CIV_NBL, CIV_WPM, CIV_RIT, CIV_RIT_ON,
       CIV_PITCH, CIV_IF_CODE, CIV_FIELDS };
// Internal mode IDs only. On the wire these use LSB/USB plus the 26 data byte.
enum { CIV_LD = 8, CIV_UD = 9 };
enum { CIV_MAX = 11, CIV_STALE_MS = 1500 };
enum { CIV_RIT_LIMIT = 500, CIV_RIT_UNKNOWN = -10000 };
enum { TUNE_IDLE, TUNE_WAIT, TUNE_OK, TUNE_FAILED };
typedef struct {
    uint32_t hz;
    uint8_t mode, filter;
    bool vfo_mode;  // current mode includes the foreground VFO data flag
    int64_t freq_until, mode_until;
    // A legacy radio can answer an unsupported level query with a constant.
    // Retain such bytes for diagnostics only, never as a usable setting.
    bool rf_unverified, nb_unverified;
    int32_t value[CIV_FIELDS];
    int64_t until[CIV_FIELDS];
} dial_t;

typedef struct {
    dial_t dial;
    uint8_t frame[CIV_MAX], used, pending, next;
    int64_t deadline, due;
    uint32_t freq_replies, mode_replies, timeouts, rejects;
#ifdef CONFIG_G90_RADIO_CONTROL
    int32_t wanted, prior;
    uint8_t setter, verify, result, cursor, mismatch;
    int32_t returned;
    bool extended, writing, meter_low_first;
    bool mixed_hint, mixed_levels;
    bool using_vfo_query;
    uint8_t rit_misses;
    int64_t next_vfo_probe;
    uint32_t meter_replies;
    uint16_t meter_wire;
    int64_t next_poll, retry_after[CIV_FIELDS];
#endif
} civ_t;

const char *civ_mode(uint8_t mode);
static inline bool civ_ssb_mode(uint8_t mode)
{
    return mode < 2 || mode == CIV_LD || mode == CIV_UD;
}
size_t civ_next(civ_t *cat, int64_t now, uint8_t out[CIV_MAX]);
void civ_feed(civ_t *cat, int64_t now, const uint8_t *data, size_t length);
bool civ_packet_valid(const civ_t *cat, const uint8_t *packet, size_t n);
#ifdef CONFIG_G90_RADIO_CONTROL
bool civ_level_unverified(const dial_t *d, uint8_t field);
int civ_step_level(uint8_t field, int raw, bool up);
bool civ_tune(civ_t *cat, int64_t now, uint8_t field, int32_t value);
bool civ_writable(uint8_t field, int32_t value);
#endif
