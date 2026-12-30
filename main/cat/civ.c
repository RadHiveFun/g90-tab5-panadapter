// Xiegu CI-V reference tables 1, 2-1, 2-2 and 2-6. One request in flight.
#include "civ.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#endif

enum { RADIO = 0x70, HOST = 0xe0, PRE = 0xfe, END = 0xfd,
       SET_FREQ = 5, SET_MODE = 6, ACCEPT = 0xfb, REJECT = 0xfa };
enum { BYTE, LEVEL, OFFSET, ATTENUATOR };
typedef struct {
    uint8_t op, sub, format;
    int16_t max;
    bool writable;
} control_t;

#ifdef CONFIG_G90_RADIO_CONTROL
// Each row describes the read and (only where supported) write shape.
// 1C 00 is strictly a query. On this radio it cannot detect external PTT.
static const control_t fields[CIV_FIELDS] = {
    [CIV_SMETER] = {0x15, 0x02, LEVEL, 255, false},
    [CIV_RXTX]   = {0x1c, 0x00, BYTE, 1, false},
    [CIV_AF]     = {0x14, 0x01, LEVEL, 255, true},
    [CIV_RF]     = {0x14, 0x02, LEVEL, 255, true},
    [CIV_PRE]    = {0x16, 0x02, BYTE, 1, true},
    [CIV_ATT]    = {0x11, 0x00, ATTENUATOR, 1, true},
    [CIV_AGC]    = {0x16, 0x12, BYTE, 3, true},
    [CIV_NB]     = {0x16, 0x22, BYTE, 1, true},
    [CIV_NBL]    = {0x14, 0x12, LEVEL, 255, true},
    [CIV_WPM]    = {0x14, 0x0c, LEVEL, 255, true},
    // G90 uses the signed offset itself as the switch. CIV_RIT_ON is
    // derived from the same reply, never a second command.
    [CIV_RIT]    = {0x21, 0x00, OFFSET, CIV_RIT_LIMIT, true},
    // G90S returns a raw width index. Both direct and edge writes returned FA.
    [CIV_IF_CODE]= {0x1a, 0x03, BYTE, 255, false},
    [CIV_PITCH]  = {0x14, 0x09, LEVEL, 255, false},
};
static uint8_t bcd(unsigned n) { return ((n / 10 % 10) << 4) | (n % 10); }
#endif

const char *civ_mode(uint8_t mode)
{
    static const char *const modes[] = {"LSB","USB","AM","CW",NULL,"NFM",NULL,"CWR","L-D","U-D"};
    return mode < sizeof(modes)/sizeof(*modes) ? modes[mode] : NULL;
}

static int decimal(uint8_t v)
{
    if ((v & 15) > 9 || (v >> 4) > 9) return -1;
    return (v >> 4)*10 + (v & 15);
}

static bool frequency(const uint8_t *data, uint32_t *out)
{
    uint64_t hz = 0;
    for (int i = 4; i >= 0; --i) {
        int digits = decimal(data[i]);
        if (digits < 0) return false;
        hz = hz * 100 + digits;
    }
    if (!hz || hz > UINT32_MAX) return false;
    *out = hz;
    return true;
}

#ifdef CONFIG_G90_RADIO_CONTROL
bool civ_level_unverified(const dial_t *d, uint8_t field)
{
    return (field == CIV_RF && d->rf_unverified) || (field == CIV_NBL && d->nb_unverified);
}

// APP 1.75 / BASE 1.76 floors AF volume twice. The measured 13->9,
// 26->18, 32->27 and 51->45 fit a span of 28 steps. NB has 10 steps.
// RF gain spans 1..100 percent (99 intervals). The existing +/-8 raw
// increment corresponds to three RF points. Work in whole steps so a
// down press reverses an up press even after radio-side truncation.
// Encode the lower edge of the requested step rounded UP, so a read
// value sent back to the radio does not slip down a second step.
static int level_steps(uint8_t field)
{
    return field == CIV_AF ? 28 : field == CIV_RF ? 99 : field == CIV_NBL ? 10 : 0;
}

int civ_step_level(uint8_t field, int raw, bool up)
{
    const int steps = level_steps(field);
    if (!steps || raw < 0 || raw > 255) return -1;
    int index = (raw * steps + 127) / 255;
    int step = field == CIV_RF ? 3 : 1;
    index += up ? step : -step;
    if (index <= 0) return 0;
    if (index >= steps) return 255;
    return (index * 255 + steps - 1) / steps;
}

static bool matches_readback(const civ_t *cat, int32_t actual)
{
    if (civ_level_unverified(&cat->dial, cat->pending)) return false;
    if (actual == cat->wanted) return true;
    if (cat->pending == CIV_RF && !cat->mixed_levels) return false;
    const int steps = level_steps(cat->pending);
    // An ACK, a value near the target or the original unchanged value
    // alone cannot confirm a write. Match only the calculated step.
    if (!steps || actual == cat->prior || cat->wanted == cat->prior) return false;
    const int index = cat->wanted * steps / 255;
    return actual == index * 255 / steps;
}

bool civ_writable(uint8_t field, int32_t value)
{
    if (field == CIV_FREQ) return value >= 500000 && value <= 30000000;
    if (field == CIV_MODE) return value >= 0 && value <= CIV_UD && civ_mode(value);
    // The G90S loses the tens digit of negative, non-decade offsets.
    if (field == CIV_RIT && value < 0 && value % 10) return false;
    return field < CIV_FIELDS && fields[field].writable &&
           value >= (field == CIV_RIT ? -CIV_RIT_LIMIT : 0) && value <= fields[field].max;
}

bool civ_tune(civ_t *cat, int64_t now, uint8_t field, int32_t value)
{
    if (!civ_writable(field, value) || cat->result == TUNE_WAIT ||
        now >= cat->dial.freq_until || now >= cat->dial.mode_until) return false;
    if (field == CIV_MODE && (cat->dial.filter < 1 || cat->dial.filter > 3 ||
                             (value >= CIV_LD && !cat->dial.vfo_mode))) return false;
    if (field > CIV_MODE && (now >= cat->dial.until[field] ||
                             civ_level_unverified(&cat->dial, field))) return false;
    if (field == CIV_RIT && value && cat->dial.value[field] == CIV_RIT_UNKNOWN) return false;
    cat->prior = cat->dial.value[field];
    cat->mismatch = 0;
    cat->setter = field;
    cat->wanted = value;
    cat->result = TUNE_WAIT;
    cat->due = now;
    return true;
}

// Interleave dial queries with the meter and settings. Back off individually
// when older radio firmware ignores or rejects a particular command.
static uint8_t poll_field(civ_t *cat, int64_t now)
{
    static const uint8_t schedule[] = {
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_AF,CIV_FREQ,CIV_RXTX,CIV_SMETER,CIV_RF,
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_PRE,CIV_FREQ,CIV_RXTX,CIV_SMETER,CIV_ATT,
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_AGC,CIV_FREQ,CIV_RXTX,CIV_SMETER,CIV_NB,
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_NBL,CIV_FREQ,CIV_RXTX,CIV_SMETER,CIV_WPM,
#ifdef CONFIG_G90_CAT_RIT
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_RIT,
#endif
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_PITCH,CIV_FREQ,CIV_RXTX,CIV_SMETER,CIV_MODE,
        CIV_FREQ,CIV_MODE,CIV_SMETER,CIV_IF_CODE,
    };
    if (now >= cat->dial.freq_until || now >= cat->dial.mode_until)
        return cat->next == CIV_MODE ? CIV_MODE : CIV_FREQ;
    if (cat->dial.freq_until - now < 600) return CIV_FREQ;
    if (cat->dial.mode_until - now < 600) return CIV_MODE;
    for (;;) {
        uint8_t f = schedule[cat->cursor];
        cat->cursor = (cat->cursor + 1) % sizeof(schedule);
        if (f == CIV_IF_CODE && !cat->dial.vfo_mode) continue;
        if (f == CIV_RIT && cat->rit_misses >= 2) continue;
        if (f <= CIV_MODE || now >= cat->retry_after[f]) return f;
    }
}

// The updated G90S returns decimal hundreds and tens, then the low
// four bits of the original integer. E.g. 01 2e = 126 and 00 12 = 18.
// There is at most one integer per decade with a given low nibble.
// Apply this only to two-byte level REPLIES. Requests remain packed BCD.
static int mixed_level(const uint8_t *p)
{
    if (p[0] > 2 || (p[1] >> 4) > 9) return -1;
    unsigned base = 100u*p[0] + 10u*(p[1] >> 4);
    unsigned units = (p[1] - base) & 15u;
    return units < 10 && base + units <= 255 ? (int)(base + units) : -1;
}

// SET always uses unsigned packed magnitude and a separate sign. On GET
// the upgraded G90S packs *negative* decimal digits for negative offsets.
// E.g. -70 -> 90 00 01, -110 -> F0 FF 01. See verification/dev21/rit/range.log.
static bool rit_reply(const uint8_t *p, int len, int *value)
{
    if (len != 3 || p[2] > 1) return false;
    if (!p[2]) {
        int lo = decimal(p[0]), hi = decimal(p[1]);
        if (lo < 0 || hi < 0) return false;
        *value = lo + 100 * hi;
        return *value <= CIV_RIT_LIMIT;
    }
    unsigned hundreds = (uint8_t)(0u - p[1]);
    if (hundreds > 5) return false;
    if (p[0] & 15) {
        // A nonzero negative units digit masks the tens nibble. For
        // instance -101 and -111 both return FF FF 01. Allow clear only.
        if (p[0] < 0xf7 || hundreds == 5) return false;
        *value = CIV_RIT_UNKNOWN;
        return true;
    }
    unsigned tens = (uint8_t)(0u - p[0]) >> 4;
    unsigned magnitude = 100 * hundreds + 10 * tens;
    if (tens > 9 || !magnitude || magnitude > CIV_RIT_LIMIT) return false;
    *value = -(int)magnitude;
    return true;
}

static bool control_reply(civ_t *cat, int64_t now)
{
    unsigned field = cat->pending;
    const control_t *def = &fields[field];
    const uint8_t *p = cat->frame + 5;
    int len = cat->used - 5;
    if (def->format != ATTENUATOR) {
        if (len < 1 || *p++ != def->sub) return false;
        --len;
    }
    int v;
    if (def->format == OFFSET) {
        if (!rit_reply(p, len, &v)) return false;
#ifdef ESP_PLATFORM
        if (cat->verify || now >= cat->dial.until[field] || cat->dial.value[field] != v)
            ESP_LOGI("g90", "RIT reply 21 00 %02x %02x %02x", p[0], p[1], p[2]);
#endif
        cat->dial.value[CIV_RIT_ON] = v != 0;
        cat->dial.until[CIV_RIT_ON] = now + 12000;
    } else if (def->format == LEVEL) {
        // APP 1.75 can omit the leading 00 and reverse the meter bytes.
        if (len != 1 && len != 2) return false;
        if (len == 2 && (cat->mixed_levels || (p[1] & 15) > 9)) {
            v = mixed_level(p);
            if (v < 0) return false;
            if (!cat->mixed_levels) {
                // Require two independent non-BCD polls before interpreting
                // ambiguous levels. A verification cannot establish a format.
                if (cat->verify) return false;
                if (!cat->mixed_hint) {
                    cat->mixed_hint = true;
                    cat->dial.until[field] = 0;
                    return true;  // quarantine the first sample until repolled
                }
                cat->mixed_levels = true;
                for (int i = CIV_SMETER; i < CIV_FIELDS; ++i)
                    if (fields[i].format == LEVEL) cat->dial.until[i] = 0;
            }
        } else {
            int a = decimal(p[0]), b = len == 2 ? decimal(p[1]) : 0;
            if (a < 0 || b < 0) return false;
            v = len == 1 ? a : a * 100 + b;
            if (field == CIV_SMETER && len == 2) {
                // The bench meter returned 07 01. Only the low-pair-first
                // interpretation fits 0..255. Remember unambiguous order per
                // connection, never apply it to gain settings or writes.
                int reversed = b * 100 + a;
                if (v > def->max && reversed > def->max) return false;
                if (v > def->max || reversed > def->max) cat->meter_low_first = v > def->max;
                if (cat->meter_low_first) v = reversed;
            }
        }
        if (field == CIV_SMETER) {
            cat->meter_wire = len == 1 ? p[0] : (p[0] << 8) | p[1];
            cat->meter_replies++;
        }
    } else {
        if (len != 1) return false;
        v = p[0];
        if (field == CIV_ATT && (v == 0x0c || v == 0x10 || v == 0x12)) v = 1;
        if (field == CIV_PRE && v == 2) v = 1;
    }
    if (v > def->max) return false;
    // Legacy G90S replies to 14 02 with 00 at a front-panel RF gain of
    // 50%, and to 14 12 with 02 55 even at NB level 5. Do not use these
    // endpoints until a different reading proves the control is live.
    // A stale link or a new USB session must establish support again.
    bool established = now < cat->dial.until[field] && !civ_level_unverified(&cat->dial, field);
    if (field == CIV_RF) cat->dial.rf_unverified = !established && (v == 0 || v == 255);
    if (field == CIV_NBL) cat->dial.nb_unverified = !established && v == 255;
    cat->dial.value[field] = v;
    cat->dial.until[field] = now + (field <= CIV_RXTX ? CIV_STALE_MS : field == CIV_IF_CODE ? 4500 : 12000);
    return true;
}
#endif

static size_t encode(const civ_t *cat, uint8_t field, uint8_t *out)
{
    out[0] = out[1] = PRE;
    out[2] = RADIO;
    out[3] = HOST;
    size_t n = 5;
    out[4] = field;
#ifdef CONFIG_G90_RADIO_CONTROL
    if (field >= CIV_FIELDS || field < CIV_FREQ || field == CIV_RIT_ON) return 0;
    if (field == CIV_MODE && cat->using_vfo_query) {
        out[4] = 0x26;
        out[n++] = 0;  // selected VFO only
    }
    if (field > CIV_MODE) {
        const control_t *d = &fields[field];
        out[4] = d->op;
        if (d->format != ATTENUATOR) out[n++] = d->sub;
    }
    if (cat->writing) {
        int32_t value = cat->wanted;
        if (!civ_writable(field, value)) return 0;
        if (field == CIV_FREQ) {
            out[4] = SET_FREQ;
            for (int i=0; i<5; ++i, value/=100) out[n++] = bcd(value);
        } else if (field == CIV_MODE) {
            if (cat->dial.filter < 1 || cat->dial.filter > 3) return 0;
            if (cat->using_vfo_query) {
                if (!cat->dial.vfo_mode) return 0;
                out[n++] = value >= CIV_LD ? value - CIV_LD : value;
                out[n++] = value >= CIV_LD;
            } else {
                if (value >= CIV_LD) return 0;
                out[4] = SET_MODE;
                out[n++] = value;
            }
            out[n++] = cat->dial.filter;
        } else if (fields[field].format == LEVEL) {
            out[n++] = bcd(value/100);
            out[n++] = bcd(value);
        } else if (field == CIV_RIT) {
            unsigned hz = value < 0 ? -value : value;
            out[n++] = bcd(hz);
            out[n++] = bcd(hz/100);
            out[n++] = value < 0;
        } else out[n++] = value;
    }
#else
    (void)cat;
    if (field != CIV_FREQ && field != CIV_MODE) return 0;
#endif
    out[n++] = END;
    return n;
}

bool civ_packet_valid(const civ_t *cat, const uint8_t *packet, size_t n)
{
    uint8_t expected[CIV_MAX];
    if (!n || n > CIV_MAX || !cat->pending || n != encode(cat, cat->pending, expected))
        return false;
    if (packet[4] == 0x1c && (n != 7 || packet[5] != 0)) return false;
    return !memcmp(expected, packet, n);
}

static void finish(civ_t *cat, int64_t now, bool success)
{
    cat->due = now + 100;
#ifdef CONFIG_G90_RADIO_CONTROL
    if (cat->extended) cat->due = now;
    if (cat->pending == CIV_RIT && !cat->writing) {
        if (success) cat->rit_misses = 0;
        else {
            cat->dial.until[CIV_RIT_ON] = 0;
            if (!cat->verify && cat->rit_misses < 2) ++cat->rit_misses;
        }
    }
    // Probe older firmware with a read only. Never downgrade after a valid
    // 26 reply: a legacy 04 reply cannot verify USB versus USB data.
    if (cat->pending == CIV_MODE && cat->using_vfo_query && !success && !cat->dial.vfo_mode)
        cat->next_vfo_probe = now + 60000;
    if (cat->writing) {
        // Always verify, even if the ACK was lost. Never repeat a write.
        cat->writing = false;
        cat->verify = cat->pending;
    } else if (cat->pending == cat->verify) {
        int32_t actual = cat->pending == CIV_FREQ ? (int32_t)cat->dial.hz :
                         cat->pending == CIV_MODE ? cat->dial.mode : cat->dial.value[cat->pending];
        cat->result = success && matches_readback(cat, actual) ? TUNE_OK : TUNE_FAILED;
        cat->mismatch = success && cat->result == TUNE_FAILED ? cat->pending : 0;
        cat->returned = actual;
#ifdef ESP_PLATFORM
        ESP_LOGI("g90", "CAT write field=%u requested=%ld read=%ld %s", cat->pending,
                 (long)cat->wanted, (long)actual, !success ? "no readback" :
                 cat->result == TUNE_OK ? "confirmed" : "mismatch");
#endif
        cat->verify = 0;
        if (!success && cat->pending > CIV_MODE) {
            cat->dial.until[cat->pending] = 0;
            cat->retry_after[cat->pending] = now + 15000;
        }
    } else if (!success && cat->pending > CIV_MODE) {
        cat->retry_after[cat->pending] = now + 15000;
        cat->dial.until[cat->pending] = 0;
    }
#else
    (void)success;
#endif
    cat->used = cat->pending = 0;
}

size_t civ_next(civ_t *cat, int64_t now, uint8_t out[CIV_MAX])
{
    if (cat->pending) {
        if (now < cat->deadline) return 0;
        cat->timeouts++;
        finish(cat, now, false);
    }
    if (now < cat->due) return 0;
    uint8_t field = cat->next == CIV_MODE ? CIV_MODE : CIV_FREQ;
#ifdef CONFIG_G90_RADIO_CONTROL
    if (now >= cat->dial.freq_until || now >= cat->dial.mode_until) {
        // Relearn encoding after a radio disconnect even if USB stayed up.
        cat->dial.until[CIV_IF_CODE] = 0;
        cat->dial.until[CIV_RIT] = cat->dial.until[CIV_RIT_ON] = 0;
        cat->rit_misses = 0;
        cat->retry_after[CIV_RIT] = 0;
        cat->mixed_hint = cat->mixed_levels = cat->meter_low_first = false;
        for (int i = CIV_SMETER; i < CIV_FIELDS; ++i)
            if (fields[i].format == LEVEL) cat->dial.until[i] = 0;
    }
    if (cat->extended && !cat->verify && !cat->setter) {
        // Short USB callbacks must not turn idle polling into a wire-speed loop.
        if (now < cat->next_poll) return 0;
        cat->next_poll = now + 40;
        field = poll_field(cat, now);
    }
    if (cat->verify) field = cat->verify;
    else if (cat->setter) {
        if (now >= cat->dial.freq_until || now >= cat->dial.mode_until ||
            (cat->setter > CIV_MODE && (now >= cat->dial.until[cat->setter] ||
                                        civ_level_unverified(&cat->dial, cat->setter)))) {
            cat->result = TUNE_FAILED;
        } else {
            field = cat->setter;
            cat->writing = true;
        }
        cat->setter = 0;
    }
    cat->using_vfo_query = field == CIV_MODE &&
        (cat->dial.vfo_mode || (cat->extended && cat->dial.freq_until > now &&
                               !cat->writing && !cat->verify && now >= cat->next_vfo_probe));
#endif
    cat->pending = field;
    cat->next = field == CIV_FREQ ? CIV_MODE : CIV_FREQ;
    cat->deadline = now + 250;
    cat->used = 0;
    return encode(cat, field, out);
}

static void reply(civ_t *cat, int64_t now)
{
    const uint8_t *f = cat->frame;
    if (cat->used < 5 || f[2] != HOST || f[3] != RADIO) return;
#ifdef CONFIG_G90_RADIO_CONTROL
    if (cat->used == 5 && f[4] == REJECT) {
        cat->rejects++;
        if (cat->writing) {
            cat->writing = false;
            cat->result = TUNE_FAILED;
        }
        finish(cat, now, false);
        return;
    }
    if (cat->writing) {
        // G90S responds to 11 xx with the actual ATT code (00/0C)
        // instead of FB. Still issue the independent verification query.
        if ((cat->used == 5 && f[4] == ACCEPT) ||
            (cat->pending == CIV_ATT && f[4] == fields[CIV_ATT].op &&
             cat->used == 6 && (f[5] == 0 || f[5] == 0x0c)))
            finish(cat, now, true);
        return;
    }
    if (cat->pending > CIV_MODE) {
        if (f[4] == fields[cat->pending].op && control_reply(cat, now))
            finish(cat, now, true);
        return;
    }
#endif
    if (cat->pending == CIV_MODE) {
        uint8_t mode, filter;
#ifdef CONFIG_G90_RADIO_CONTROL
        if (cat->using_vfo_query) {
            // FE FE E0 70 26 00 mode data filter FD. Ignore background VFO,
            // malformed flags and data on modes other than SSB.
            if (cat->used != 9 || f[4] != 0x26 || f[5] != 0 || f[6] > 7 ||
                !civ_mode(f[6]) || f[7] > 1 || (f[7] && f[6] > 1) ||
                f[8] < 1 || f[8] > 3) return;
            mode = f[6] + (f[7] ? CIV_LD : 0);
            filter = f[8];
            cat->dial.vfo_mode = true;
        } else
#endif
        {
            if (cat->used != 7 || f[4] != CIV_MODE || f[5] > 7 || !civ_mode(f[5])) return;
            mode = f[5];
            filter = f[6];
        }
        if (mode != cat->dial.mode || filter != cat->dial.filter)
            cat->dial.until[CIV_IF_CODE] = 0;
        cat->dial.mode = mode;
        cat->dial.filter = filter;
        cat->dial.mode_until = now + CIV_STALE_MS;
        cat->mode_replies++;
        finish(cat, now, true);
        return;
    }
    if (f[4] != cat->pending) return;
    if (f[4] == CIV_FREQ && cat->used == 10 && frequency(f+5, &cat->dial.hz)) {
        cat->dial.freq_until = now + CIV_STALE_MS;
        cat->freq_replies++;
    } else return;
    finish(cat, now, true);
}

void civ_feed(civ_t *cat, int64_t now, const uint8_t *data, size_t length)
{
    for (size_t i = 0; i < length && cat->pending && now < cat->deadline; ++i) {
        uint8_t b = data[i];
#ifdef CONFIG_G90_RADIO_CONTROL
        // FE and FD can be RIT digits (-200 and -300 Hz). Only the two
        // magnitude bytes in a correctly addressed 21 00 response have
        // this exception. The sign and final FD are still mandatory.
        if (cat->pending == CIV_RIT && !cat->writing &&
            (cat->used == 6 || cat->used == 7) &&
            cat->frame[2] == HOST && cat->frame[3] == RADIO &&
            cat->frame[4] == 0x21 && cat->frame[5] == 0) {
            cat->frame[cat->used++] = b;
            continue;
        }
#endif
        if (b == PRE) {
            cat->used = cat->used == 1 || cat->used == 2 ? 2 : 1;
        } else if (b == END) {
            reply(cat, now);
            cat->used = 0;
        } else if (cat->used >= 2 && cat->used < sizeof(cat->frame) - 1) {
            cat->frame[cat->used++] = b;
        } else cat->used = 0;
    }
}
