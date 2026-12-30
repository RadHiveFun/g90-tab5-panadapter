#include "link.h"
#include "civ.h"
#include "fixture.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static g90_status_t status;
static int64_t clock_ms;
static bool online, wrong_product;
static int sets, polls, lost, cold;
static enum { NORMAL, ACK_LOST, NEVER, WRONG_GEN, SESSION, FAULT, UNPLUG } scenario;

static int64_t now(void) { return clock_ms; }
static void sleep_ms(unsigned ms) { assert(ms == 25); clock_ms += ms; }
static bool attached(void) { return online; }

static void reset(void)
{
    memcpy(&status, status_reply, sizeof(status));
    online = true;
    wrong_product = false;
    clock_ms = sets = polls = lost = cold = 0;
    scenario = NORMAL;
}

static bool request(uint8_t type, uint8_t op, uint16_t value, uint16_t index,
                    uint16_t length, void *data)
{
    assert(online);
    uint8_t setup[] = {type, op, value, value >> 8, index, index >> 8, length, length >> 8};
    if (op == G90_FIRMWARE) {
        assert(!memcmp(setup, product_setup, 8));
        memset(data, 0, length);
        strcpy(data, wrong_product ? "other" : product);
        return true;
    }
    if (op == G90_SET_SOURCE) {
        assert(!memcmp(setup, iq_setup, 8));
        assert(!(status.flags & G90_CAPTURE));
        if (sets++) assert(polls >= 40);
        polls = 0;
        if (scenario == NEVER || sets <= lost) return false;
        status.requested = G90_IQ;
        status.active = G90_NONE;
        status.state = G90_SWITCHING;
        status.generation += scenario == WRONG_GEN ? 2 : 1;
        if (scenario == SESSION) status.session++;
        if (scenario == UNPLUG) online = false;
        return scenario != ACK_LOST;
    }
    assert(!memcmp(setup, status_setup, 8));
    if (cold > now()) {
        g90_status_t init = status;
        init.state = G90_INIT;
        init.active = G90_NONE;
        memcpy(data, &init, length);
        return true;
    }
    if (sets && ++polls == 4 && status.state == G90_SWITCHING) {
        status.state = scenario == FAULT ? G90_FAULT : G90_READY;
        status.active = status.requested;
    }
    memcpy(data, &status, length);
    return true;
}

static const g90_io_t io = {request, attached, now, sleep_ms};

static void test_selection(void)
{
    g90_link_t link;
    g90_device_t out;
    assert(g90_match(0xcafe, 0x4011, 0xcafe, 0x4011));
    assert(!g90_match(0x303a, 0x4010, 0x303a, 0x4010));
    assert(!g90_match(0x303a, 0x1001, 0x303a, 0x1001));
    assert(!g90_match(0xcafe, 0x4011, 0xcafe, 0x4411));
    for (int i = 0; i < 2; i++) {
        g90_device_t d[] = {{7, 1, i, !i}, {3, 2, !i, i}};
        assert(!g90_unique(d, 1, &out) && !g90_unique(d, 2, &out));
        d[0].cdc = d[0].capture = true;
        assert(g90_unique(d, 1, &out) && out.address == 7);
        d[1].cdc = d[1].capture = true;
        assert(!g90_unique(d, 2, &out));
        d[0].attachment++;
        d[0].cdc = false;
        assert(!g90_unique(d, 1, &out));
    }
    reset();
    wrong_product = true;
    assert(!g90_identify(&link, &io, NULL) && !sets);
#define BAD(change) do { reset(); change; assert(!g90_identify(&link, &io, NULL) && !sets); } while (0)
    BAD(status.magic[0] = 0);
    BAD(status.size--);
    BAD(status.version++);
    BAD(status.baud = 38400);
    BAD(status.rate = 44100);
    BAD(status.capabilities &= ~G90_CAP_CAT);
    BAD(status.capabilities &= ~G90_CAP_SOURCE);
    BAD(status.flags = 0);
    BAD(status.flags |= G90_PLAYBACK);
    BAD(status.flags |= G90_DTR);
    BAD(status.flags |= G90_RTS);
    BAD(status.flags |= G90_CAPTURE);
    BAD(status.flags |= G90_HOST_UNMUTED);
    BAD(status.error = G90_CODEC_ERROR);
    BAD(status.requested = status.active = G90_IQ);
    BAD(cold = 5025);
    assert(clock_ms == 5000);
    for (int s = NORMAL; s <= UNPLUG; s++) {
        reset();
        cold = 4975;
        scenario = s;
        assert(g90_identify(&link, &io, NULL) && !link.streaming && now() == 4975);
        assert(!g90_confirm(&link, true));
        bool ok = g90_select_iq(&link);
        if (s == NEVER) assert(sets == 3 && now() == 7975);
        else assert(sets == 1);
        assert(ok == (s == NORMAL || s == ACK_LOST));
        if (!ok) continue;
        assert(g90_select_iq(&link) && sets == 1 && !link.streaming);
        status.flags |= G90_CAPTURE;
        status.generation++;
        assert(g90_confirm(&link, true) && link.streaming);
        if (s == NORMAL) status.generation++;
        else status.session++;
        assert(!g90_confirm(&link, true) && !link.streaming);
    }
    reset();
    lost = 2;
    status.generation = UINT32_MAX;
    assert(g90_identify(&link, &io, NULL) && g90_select_iq(&link));
    assert(sets == 3 && link.generation == 0);
    status.flags |= G90_CAPTURE;
    assert(g90_confirm(&link, true));
    status.active = G90_ACC;
    assert(!g90_confirm(&link, true));
    puts("PASS  EP0 wire fixture, dual arrival order, identity, ambiguity, cold start, lost ACK, 2 retries, wrap, faults, detach, stale generation and ACC rejection");
}

static void test_cat(void)
{
    uint8_t out[CIV_MAX];
    civ_t cat = {0};
    for (size_t i = 0; i <= sizeof(freq_rx); i++) {
        cat = (civ_t){0};
        assert(civ_next(&cat, 0, out) == sizeof(freq_tx) && !memcmp(out, freq_tx, sizeof(freq_tx)));
        assert(civ_next(&cat, 20, out) == 0);
        civ_feed(&cat, 30, mode_rx, sizeof(mode_rx));
        assert(!cat.dial.mode_until);
        civ_feed(&cat, 35, freq_rx, i);
        civ_feed(&cat, 40, freq_rx+i, sizeof(freq_rx)-i);
        assert(cat.dial.hz == 14074000 && cat.dial.freq_until);
        assert(civ_next(&cat, 140, out) == sizeof(mode_tx) && !memcmp(out, mode_tx, sizeof(mode_tx)));
        for (size_t j = 0; j < sizeof(mode_rx); j++) civ_feed(&cat, 150, mode_rx+j, 1);
        assert(!strcmp(civ_mode(cat.dial.mode), "USB") && cat.dial.filter == 2);
    }
#ifdef CONFIG_G90_RADIO_CONTROL
    assert(!civ_tune(&cat, 151, CIV_MODE, 4) && !civ_tune(&cat, 151, CIV_FREQ, 0));
    const uint8_t ack[] = {0xfe,0xfe,0xe0,0x70,0xfb,0xfd};
    const uint8_t step[] = {0xfe,0xfe,0x70,0xe0,5,0,0x41,7,0x14,0,0xfd};
    const uint8_t lsb[] = {0xfe,0xfe,0x70,0xe0,6,0,2,0xfd};
    assert(civ_tune(&cat, 151, CIV_FREQ, 14074100));
    assert(civ_next(&cat, 152, out) == 11 && !memcmp(step, out, 11));
    civ_feed(&cat, 160, ack, sizeof(ack));
    assert(cat.result == TUNE_WAIT && cat.dial.hz == 14074000);
    assert(civ_next(&cat, 260, out) == 6 && out[4] == CIV_FREQ);
    uint8_t changed[sizeof(freq_rx)];
    memcpy(changed, freq_rx, sizeof(changed));
    changed[12] = 0x41;
    civ_feed(&cat, 265, changed, sizeof(changed));
    assert(cat.result == TUNE_OK && cat.dial.hz == 14074100);
    assert(civ_tune(&cat, 270, CIV_FREQ, 14074000));
    assert(civ_next(&cat, 270, out) == 11 && out[6] == 0x40);
    assert(!civ_next(&cat, 520, out));
    assert(civ_next(&cat, 620, out) == 6 && out[4] == CIV_FREQ);
    civ_feed(&cat, 625, freq_rx, sizeof(freq_rx));
    assert(cat.result == TUNE_OK && cat.dial.hz == 14074000);
    assert(civ_tune(&cat, 640, CIV_MODE, 0));
    assert(civ_next(&cat, 640, out) == 8 && !memcmp(out, lsb, 8));
    civ_feed(&cat, 650, ack, sizeof(ack));
    assert(civ_next(&cat, 750, out) == 6 && out[4] == CIV_MODE);
    civ_feed(&cat, 755, mode_rx, sizeof(mode_rx));
    assert(cat.result == TUNE_FAILED && cat.dial.mode == 1);
    assert(!civ_tune(&cat, 3000, CIV_MODE, 0));
    puts("PASS  isolated setter build, BCD +100 Hz and restore, missing ACK, mode mismatch, stale interlock");
#endif
    cat = (civ_t){0};
    assert(civ_next(&cat, 0, out) == 6);
    uint8_t bad[sizeof(freq_rx)];
    for (int j = 8; j < 16; j++) {
        memcpy(bad, freq_rx, sizeof(bad));
        bad[j] = 0xab;
        civ_feed(&cat, 40, bad, sizeof(bad));
        assert(!cat.dial.hz);
    }
    uint8_t noise[200] = {0xfe,0xfe,0xe0,0x70,3};
    civ_feed(&cat, 50, noise, sizeof(noise));
    civ_feed(&cat, 60, freq_rx, sizeof(freq_rx)-1);
    civ_feed(&cat, 250, freq_rx, sizeof(freq_rx));
    assert(!cat.dial.hz && !civ_next(&cat, 251, out));
    assert(civ_next(&cat, 351, out) == 6 && out[4] == CIV_MODE);
    civ_feed(&cat, 352, mode_rx, sizeof(mode_rx));
    assert(cat.dial.mode_until == 1852);
    for (int now = 450; now <= 10000; now += 10) {
        size_t n = civ_next(&cat, now, out);
        if (n) assert(n == 6 && (!memcmp(out, freq_tx, n) || !memcmp(out, mode_tx, n)));
    }
    assert(cat.dial.mode_until < 10000);
    puts("PASS  14.074000 MHz USB filter 02, splits/coalescing, echo, addresses, BCD, timeout, stale CAT, only 03/04 during polling");
}

int main(void) { test_selection(); test_cat(); }
