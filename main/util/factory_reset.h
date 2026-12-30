#pragma once

#include <stdbool.h>

// Selective NVS reset — clears stuck persisted state without an esptool
// full-chip erase, so a bad stored value can be cleared in the field while
// keeping the QSO log (ADIF lives in SPIFFS, which is never touched here).
//
// A settings reset erases only the G90 namespace in user_nvs and keeps
// its WiFi keys. A network reset clears system NVS and G90 WiFi keys.
// Apply these on reboot before opening the normal settings handles.

#ifdef __cplusplus
extern "C" {
#endif

// Apply the reset flagged by a prior factory_reset_request(). Call this
// FIRST in app_main, before nvs_flash_init()/settings_init(). No-op on a normal
// boot (including a cold power-on: the RTC flag is magic-guarded).
void factory_reset_apply_pending(void);

// Flag the requested reset and reboot to apply them (after a
// short delay so an in-flight HTTP response can flush first). At least one of
// the two flags should be true; both options preserve the ADIF log.
void factory_reset_request(bool reset_settings, bool reset_network);

#ifdef __cplusplus
}
#endif
