#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// The signed manifest covers the payload length, its SHA-256 and the
// ESP32-P4 header and application descriptor. See tools/g90_ota.py.
enum { OTA_ENVELOPE = 128, OTA_PREFIX = 288, OTA_META = 44 };

static bool g90_version(const char *s, unsigned v[4])
{
    if (*s++ != 'v') return false;
    for (unsigned i = 0; i < 4; ++i) {
        const char *start = s;
        v[i] = 0;
        while (*s >= '0' && *s <= '9') {
            if (s - start == 5) return false;
            v[i] = 10 * v[i] + (*s++ - '0');
        }
        if (s == start || (*start == '0' && s - start > 1)) return false;
        if (i < 2 && *s++ != '.') return false;
        if (i == 2) {
            if (strncmp(s, "-G90.", 5)) return false;
            s += 5;
        }
    }
    return !*s && v[3] != 0;
}

static bool g90_version_allowed(const char *candidate, const char *running, bool same_elf)
{
    unsigned a[4], b[4];
    if (!g90_version(candidate, a) || !g90_version(running, b)) return false;
    for (int i = 0; i < 4; ++i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return same_elf; // Allow reinstallation of this exact build for recovery.
}

static inline const char *g90_manifest_check(const uint8_t *hdr, const uint8_t *app,
                                     size_t size, size_t capacity,
                                     const char *running, const uint8_t *elf)
{
    uint32_t expected;
    memcpy(&expected, hdr + 8, sizeof expected);  // little-endian P4
    if (size < OTA_PREFIX + 32 || size > capacity || expected != size)
        return "Incorrect image size or insufficient OTA space";
    if (memcmp(hdr, "G90OTA1", 8) || hdr[44] < 8 || hdr[44] > 72)
        return "Select a signed .g90 update";
    for (unsigned i = 45 + hdr[44]; i < OTA_ENVELOPE; i++)
        if (hdr[i]) return "Invalid update header";
    if (app[0] != 0xe9 || app[12] != 0x12 || app[13] || app[23] != 1 ||
        memcmp(app + 32, "\x32\x54\xcd\xab", 4) ||
        memcmp(app + 80, "tab5_g90_rx", sizeof "tab5_g90_rx"))
        return "This image is not a Tab5 G90 application";
    const char *version = (const char *)(app + 48);
    if (!memchr(version, 0, 32) ||
        !g90_version_allowed(version, running, !memcmp(elf, app + 176, 32)))
        return "Expected a newer G90 release or this exact build";
    return NULL;
}
