#pragma once
#include <stddef.h>
#include <stdint.h>

// Draft device-recipient vendor EP0 protocol. All multibyte fields are LE.
// SET_SOURCE uses a zero-length 0x40 request. ACK accepts the request.
// Wait for READY and active == requested in the same session before use.
enum {
    G90_INDEX = 0x4739, G90_VERSION = 1, G90_REPLY_SIZE = 32,
    G90_STATUS = 0x60, G90_SET_SOURCE = 0x61, G90_FIRMWARE = 0x62,
    G90_ENTER_ROM = 0x63, G90_STATS = 0x64,
    G90_CAP_SOURCE = 1, G90_CAP_CAT = 2, G90_CAP_LINES = 4,
    G90_CAP_INFO = 8, G90_CAP_ROM = 16, G90_CAP_STATS = 32,
    G90_CAP_PLAYBACK = 64,
    G90_DTR = 1, G90_RTS = 2, G90_PTT = 4, G90_CW = 8,
    G90_SENSE = 16, G90_CAPTURE = 32, G90_PLAYBACK = 64, G90_MUTED = 128,
    G90_HOST_UNMUTED = 256,
    // R52 gain in whole dB, excluding the fixed -6 dB in R11.
    G90_TX_MIN_DB = -57, G90_TX_DEFAULT_DB = -37, G90_TX_MAX_DB = -20,
    G90_UART_BAUD = 19200, G90_SAMPLE_RATE = 48000,
};

enum g90_source { G90_ACC, G90_IQ, G90_NONE = 255 };
enum g90_state { G90_INIT, G90_SWITCHING, G90_READY, G90_FAULT, G90_UPDATING };
enum g90_error { G90_OK, G90_CODEC_ERROR, G90_I2S_ERROR, G90_DRAIN_ERROR, G90_USB_ERROR };
enum g90_fw_field { G90_FW_VERSION, G90_FW_ELF_SHA256, G90_FW_PRODUCT, G90_FW_BUILD };
enum g90_page { G90_RX_PAGE, G90_TX_PAGE, G90_CAT_PAGE, G90_KEYS_PAGE };

typedef struct {
    uint8_t magic[4], version, size, requested, active, state, error;
    uint16_t flags;
    uint32_t capabilities, session, generation, baud, rate;
} g90_status_t;

// All counts are cumulative from boot, modulo 2^32. RX pairs count valid
// source samples during capture. Concealment excludes intentional startup silence.
typedef struct {
    uint32_t pairs, usb_packets, usb_bytes, zero_packets, concealed_packets,
             dropped_bytes, short_reads, clips;
} g90_rx_stats_t;
typedef struct {
    uint32_t usb_packets, usb_bytes, discarded_bytes, malformed_packets,
             underflows, codec_errors, dma_frames, nonzero_left;
} g90_tx_stats_t;
typedef struct {
    uint32_t to_radio, to_usb, fifo_overflows, buffer_full, framing_errors,
             coding_mismatches, uart_short, usb_short;
} g90_cat_stats_t;
// Page 3 records even short line changes during host serial open/close.
typedef struct {
    uint32_t requests, ptt_on, ptt_off, cw_on, cw_off, link_releases, reserved[2];
} g90_key_stats_t;

_Static_assert(sizeof(g90_status_t) == G90_REPLY_SIZE && offsetof(g90_status_t, flags) == 10 &&
               offsetof(g90_status_t, capabilities) == 12 && offsetof(g90_status_t, rate) == 28,
               "G90 status ABI");
_Static_assert(sizeof(g90_rx_stats_t) == G90_REPLY_SIZE && sizeof(g90_tx_stats_t) == G90_REPLY_SIZE &&
               sizeof(g90_cat_stats_t) == G90_REPLY_SIZE &&
               sizeof(g90_key_stats_t) == G90_REPLY_SIZE, "G90 statistics ABI");
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "G90 EP0 serialization expects little endian"
#endif
