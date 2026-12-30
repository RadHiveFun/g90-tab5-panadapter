#pragma once
#include "g90_release.h"
#include "esp_http_client.h"

// Single-flight ownership across the HTTP server and the native worker.
// Never hold the worker or status spinlocks during network or flash calls.
bool ota_claim_local(void);
void ota_release_job(void);
bool ota_radio_idle(void);
void ota_clear_failure(void);
void ota_run_github(const g90_release_t *release, bool activate);
esp_http_client_handle_t ota_open_github(const char *url, uint32_t expected);
