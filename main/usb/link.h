#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <stdbool.h>
#include "g90_control.h"

enum { G90_TX_IF = 1, G90_RX_IF = 2, G90_CDC_IF = 3 };
typedef struct {
    uint8_t address;
    uintptr_t attachment;
    bool capture, cdc;
} g90_device_t;

// Count all VID/PID matches, including partially discovered devices. Both
// functions must be on the same live device. Notifications alone never bind.
bool g90_unique(const g90_device_t *devices, size_t count, g90_device_t *out);
bool g90_match(uint16_t vid, uint16_t pid, uint16_t expected_vid, uint16_t expected_pid);

typedef struct {
    bool (*request)(uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                    uint16_t length, void *data);
    bool (*attached)(void);
    int64_t (*now_ms)(void);
    void (*sleep_ms)(unsigned);
} g90_io_t;

typedef struct {
    const g90_io_t *io;
    uint32_t session, generation, capabilities;
    bool identified, selected, streaming, ptt_sense;
#ifdef CONFIG_G90_TX
    enum { G90_IDLE, G90_PREPARED, G90_KEYED } output;
#endif
} g90_link_t;

bool g90_identify(g90_link_t *link, const g90_io_t *io, const uint32_t *previous_session);
bool g90_confirm_acc(g90_link_t *link, bool capturing);
bool g90_select_iq(g90_link_t *link);
bool g90_confirm(g90_link_t *link, bool capturing);
bool g90_stats(const g90_link_t *link, enum g90_page page, void *stats);
void g90_restore_acc(g90_link_t *link);
