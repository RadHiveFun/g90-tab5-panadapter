#pragma once
#include <stdbool.h>
#include <stddef.h>

// Check only the RadHive G90 stable feed, automatically or from the Tab5.
void update_check_start(void);
void update_check_now(void);
bool update_check_in_progress(void);
bool update_check_available(void);
void update_check_get_latest(char *out, int len);
const char *g90_ota_check_error(void);

// Only the native dialog may submit either confirmation.
bool g90_ota_download(const char *shown, char *err, size_t len);
bool g90_ota_install(const char *shown, char *err, size_t len);
bool g90_ota_installing(void);
