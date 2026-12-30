#pragma once
#include "sdkconfig.h"
/* Retain the existing zero-IF receiver and original control layout. Radio
 * capability is independent of button visibility. Leave raw QMX commands and KX3 bench keying compiled out. */
#define G90_CW_RX_ONLY 1
#define G90_BYPASS_KX3_SPUR 1
#define KX3_PORT_RECEIVE_ONLY 1
#define KX3_PORT_TX_BENCH_ENABLED 0
#ifdef CONFIG_G90_TX
#define KX3_PORT_FT8_TX_ENABLED 1
#define KX3_PORT_WSPR_TX_ENABLED 1
#define KX3_PORT_JS8_TX_ENABLED 1
#else
#define KX3_PORT_FT8_TX_ENABLED 0
#define KX3_PORT_WSPR_TX_ENABLED 0
#define KX3_PORT_JS8_TX_ENABLED 0
#endif
#define KX3_BRIDGE_VID CONFIG_G90_VID
#define KX3_BRIDGE_PID CONFIG_G90_PID
#define KX3_BRIDGE_CDC_INTERFACE 3
#define KX3_CAT_BAUD_RATE 19200
#define KX3_AUDIO_SAMPLE_RATE 48000
#define KX3_AUDIO_CHANNELS 2
#define KX3_AUDIO_BITS 16
#define TAB5_WSPR_CONTROLS 1
#define TAB5_FT8_CONTROLS 1
