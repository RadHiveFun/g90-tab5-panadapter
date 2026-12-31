#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// Both the size and SHA-256 cover the entire signed .g90 file.
#define G90_OTA_TARGET "radhive-g90-tab5-v1"
#define G90_OTA_BASE "https://raw.githubusercontent.com/RadHiveFun/g90-tab5-panadapter/"
#define G90_OTA_FEED G90_OTA_BASE "main/firmware/latest.json"
#define G90_MANIFEST_MAX   512

typedef struct {
    char version[32];
    uint32_t size;
    uint8_t sha256[32];
} g90_release_t;

// Display only. Preserve raw IDs for feed parsing, OTA URLs and approvals.
void g90_release_label(const char *version, char *out, size_t len);
bool g90_release_parse(const char *text, size_t len, const char *running,
                       g90_release_t *out, bool *newer);
bool g90_release_url(const char *version, char *out, size_t len);
