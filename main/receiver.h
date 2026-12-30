#pragma once
#include "esp_err.h"
#include "civ.h"

typedef struct {
    const char *state;
    uint32_t epoch, sequence;
    int64_t time_ms, start_us;
    dial_t dial;
    bool ptt_sense;
    uint32_t rate;
#ifdef CONFIG_G90_RADIO_CONTROL
    int tuning;
    uint8_t mismatch;
    int32_t returned;
    uint32_t connection;
#endif
} rx_frame_t;

esp_err_t receiver_start(void);
bool receiver_latest(rx_frame_t *frame);
#ifdef CONFIG_G90_RADIO_CONTROL
bool receiver_tune(uint32_t connection, uint8_t field, int32_t value);
#endif
bool receiver_active(void);
void receiver_stop(void);
#ifdef CONFIG_G90_TX
esp_err_t g90_tx_window(unsigned *pending, bool previous);
#endif
