#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_http_server.h"

typedef enum { OTA_IDLE, OTA_RUNNING, OTA_DONE, OTA_FAILED } ota_state_t;

void ota_update_mark_valid(void);
ota_state_t ota_update_get_state(int *pct, char *msg, size_t msg_len);
void ota_update_get_target_version(char *out, size_t out_sz);
uint32_t ota_update_get_fail_seq(void);
bool ota_update_reboot_pending(void);
bool ota_update_restart_allowed(void);
bool ota_update_from_github(void);
bool ota_update_local_request(httpd_req_t *req);
esp_err_t ota_update_upload(httpd_req_t *req);
