#include "link.h"
#include <string.h>

bool g90_match(uint16_t vid, uint16_t pid, uint16_t expected_vid, uint16_t expected_pid)
{
    return vid && pid && vid != 0xffff && pid != 0xffff &&
           !(vid == 0x303a && (pid == 0x4010 || pid == 0x1001)) &&
           vid == expected_vid && pid == expected_pid;
}

bool g90_unique(const g90_device_t *devices, size_t count, g90_device_t *out)
{
    if (count != 1 || !devices->attachment || !devices->address ||
        !devices->capture || !devices->cdc) return false;
    *out = *devices;
    return true;
}

static bool read_page(const g90_io_t *io, uint8_t op, uint16_t index, void *dst)
{
    return io->attached() && io->request(0xc0, op, index, G90_INDEX, G90_REPLY_SIZE, dst)
           && io->attached();
}

static bool valid(const g90_status_t *s, const g90_link_t *link)
{
    const unsigned required = G90_CAP_SOURCE | G90_CAP_CAT;
    unsigned mask = G90_DTR | G90_RTS | G90_PTT | G90_CW |
                    G90_PLAYBACK | G90_HOST_UNMUTED | G90_MUTED;
    unsigned expected = G90_MUTED;
#ifdef CONFIG_G90_TX
    if (link && link->output != G90_IDLE) {
        if (!link->streaming || !link->selected) return false;
        mask |= G90_SENSE;
        expected |= G90_PLAYBACK | G90_HOST_UNMUTED;
        if (link->output == G90_KEYED) {
            // The codec unmutes only after receiving fresh PCM.
            mask &= ~G90_MUTED;
            expected = G90_PLAYBACK | G90_HOST_UNMUTED | G90_DTR | G90_PTT | G90_SENSE;
        }
    }
#else
    (void)link;
#endif
    return !memcmp(s->magic, "G90A", 4) && s->size == sizeof(*s) &&
           s->version == G90_VERSION && (s->capabilities & required) == required &&
           s->baud == G90_UART_BAUD && s->rate == G90_SAMPLE_RATE &&
           (s->flags & mask) == expected &&
           s->error == G90_OK && s->state <= G90_READY;
}

static bool ready(const g90_status_t *s, enum g90_source source)
{
    return s->state == G90_READY && s->requested == source && s->active == source;
}

static void request_source(const g90_io_t *io, enum g90_source source);

bool g90_identify(g90_link_t *link, const g90_io_t *io, const uint32_t *previous_session)
{
    *link = (g90_link_t){.io = io};
    const int64_t deadline = io->now_ms() + 5000;
    char product[G90_REPLY_SIZE];
    bool have_product = false, restoring = false, stopped = false;
    while (io->attached() && io->now_ms() < deadline) {
        if (!have_product && read_page(io, G90_FIRMWARE, G90_FW_PRODUCT, product)) {
            if (memcmp(product, "g90_uac_adapter", sizeof("g90_uac_adapter"))) return false;
            have_product = true;
        }
        g90_status_t s;
        if (have_product && read_page(io, G90_STATUS, 0, &s)) {
            if (!valid(&s, NULL)) return false;
            if (s.flags & G90_CAPTURE) {
                // Resume can re-enable the old alternate after suspend made
                // the owner's SET_INTERFACE(0) fail. Only reset IF2 when we
                // still hold the same physical device and own that old route.
                if (!previous_session || stopped) return false;
                stopped = true;
                uint8_t unused = 0;
                io->request(0x01, 0x0b, 0, G90_RX_IF, 0, &unused);
                io->sleep_ms(25);
                continue; // Require fresh status even if the ACK was lost.
            }
            if (s.state == G90_READY) {
                // An interrupted teardown (e.g. ambiguity while two adapters
                // were present) may leave our own route selected. Only undo
                // this for the same still-held USB attachment and session.
                if (ready(&s, G90_IQ) && previous_session && *previous_session == s.session) {
                    if (!restoring) request_source(io, G90_ACC);
                    restoring = true;
                    io->sleep_ms(25);
                    continue;
                }
                if (!ready(&s, G90_ACC) || io->now_ms() > deadline) return false;
                link->session = s.session;
                link->generation = s.generation;
                link->capabilities = s.capabilities;
                link->identified = true;
                return true;
            }
        }
        io->sleep_ms(25);
    }
    return false;
}

static bool same(const g90_link_t *link, const g90_status_t *s)
{
    return valid(s, link) && s->session == link->session && s->capabilities == link->capabilities;
}

static void request_source(const g90_io_t *io, enum g90_source source)
{
    // An EP0 completion (or its loss) says nothing about codec readiness.
    uint8_t unused = 0;
    io->request(0x40, G90_SET_SOURCE, source, G90_INDEX, 0, &unused);
}

bool g90_select_iq(g90_link_t *link)
{
    if (!link->identified || link->streaming) return false;
    if (link->selected) return g90_confirm(link, false);
    const g90_io_t *io = link->io;
    const uint32_t next = link->generation + 1u;
    for (int attempt = 0; attempt < 3; ++attempt) {
        g90_status_t s;
        // Includes the status-first check before each possible retransmission.
        if (!read_page(io, G90_STATUS, 0, &s) || !same(link, &s) || (s.flags & G90_CAPTURE))
            return false;
        const int64_t deadline = io->now_ms() + 1000;
        if (ready(&s, G90_ACC) && s.generation == link->generation) {
            request_source(io, G90_IQ);
        } else if (s.requested != G90_IQ || s.generation != next) {
            return false;
        }
        while (io->attached() && io->now_ms() < deadline) {
            io->sleep_ms(25);
            if (!read_page(io, G90_STATUS, 0, &s)) continue;
            if (!same(link, &s) || (s.flags & G90_CAPTURE)) return false;
            if (ready(&s, G90_IQ)) {
                if (s.generation != next || io->now_ms() > deadline) return false;
                link->generation = next;
                link->selected = true;
                return true;
            }
            if (s.generation != next && s.generation != link->generation) return false;
        }
    }
    return false;
}

static bool confirm_route(g90_link_t *link, enum g90_source source, bool capturing)
{
    g90_status_t s;
    if (!link->identified || !read_page(link->io, G90_STATUS, 0, &s) ||
        !same(link, &s) || !ready(&s, source) || !!(s.flags & G90_CAPTURE) != capturing ||
        (s.generation != link->generation &&
         !(capturing && !link->streaming && s.generation == link->generation + 1u))) {
        link->selected = link->streaming = false;
        return false;
    }
    link->generation = s.generation;
    link->ptt_sense = (s.flags & G90_SENSE) != 0;
    link->streaming = capturing;
    return true;
}

bool g90_confirm(g90_link_t *link, bool capturing)
{
    return link->selected && confirm_route(link, G90_IQ, capturing);
}

bool g90_confirm_acc(g90_link_t *link, bool capturing)
{
    return !link->selected && confirm_route(link, G90_ACC, capturing);
}

bool g90_stats(const g90_link_t *link, enum g90_page page, void *stats)
{
    return link->identified && (link->capabilities & G90_CAP_STATS) &&
           read_page(link->io, G90_STATS, page, stats);
}

void g90_restore_acc(g90_link_t *link)
{
    // For a local restart without re-enumeration. Never touch a new session.
    g90_status_t s;
    if (link->identified && read_page(link->io, G90_STATUS, 0, &s) &&
        same(link, &s) && !(s.flags & G90_CAPTURE) && ready(&s, G90_IQ))
        request_source(link->io, G90_ACC);
    *link = (g90_link_t){0};
}
