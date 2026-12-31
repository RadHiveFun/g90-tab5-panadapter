#include "g90_release.h"
#include "g90_ota_format.h"
#include "cJSON.h"
#include <stdio.h>

void g90_release_label(const char *version, char *out, size_t len)
{
    // Preserve published names through v2.5.1-G90.30. Later upstream
    // bases can start at r1 since the base is compared before the revision.
    unsigned v[4];
    if (version && g90_version(version, v) &&
        g90_version_allowed(version, "v2.5.1-G90.30", false))
        snprintf(out, len, "v%u.%u.%u-G90-r%u", v[0], v[1], v[2], v[3]);
    else
        snprintf(out, len, "%s", version ? version : "");
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

bool g90_release_parse(const char *text, size_t len, const char *running,
                       g90_release_t *out, bool *newer)
{
    unsigned cur[4], next[4];
    if (!text || !out || !newer || !running || !len || len > G90_MANIFEST_MAX || !g90_version(running, cur)) return false;
    // Bound cJSON recursion and reject embedded NULs, escaped field names
    // and extra payloads. This channel has just four flat, printable fields.
    if (text[0] != '{' || memchr(text, 0, len) || memchr(text, '\\', len) ||
        memchr(text, '[', len) || memchr(text + 1, '{', len - 1)) return false;
    const char *end = NULL;
    cJSON *j = cJSON_ParseWithLengthOpts(text, len, &end, false);
    if (!j) return false;
    bool ok = false;
    while (end < text + len && strchr(" \r\n\t", *end)) end++;
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(j, "size");
    const char *tag = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "version"));
    const char *target = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "target"));
    const char *sha = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "sha256"));
    if (end != text + len || !cJSON_IsObject(j) || cJSON_GetArraySize(j) != 4 ||
        !target || strcmp(target, G90_OTA_TARGET) || !tag || !g90_version(tag, next) ||
        !sha || strlen(sha) != 64 || !cJSON_IsNumber(size) ||
        size->valuedouble != size->valueint ||
        size->valueint < OTA_ENVELOPE + OTA_PREFIX + 32 ||
        size->valueint > OTA_ENVELOPE + 0x6d0000) goto done;
    g90_release_t release = { .size = (uint32_t)size->valueint };
    for (size_t i = 0; i < 32; i++) {
        int hi = hex_digit(sha[2*i]), lo = hex_digit(sha[2*i+1]);
        if (hi < 0 || lo < 0) goto done;
        release.sha256[i] = (uint8_t)((hi << 4) | lo);
    }
    // The canonical G90 parser allows at most 28 bytes plus the terminator.
    strcpy(release.version, tag);
    *out = release;
    *newer = g90_version_allowed(tag, running, false);
    ok = true;
done:
    cJSON_Delete(j);
    return ok;
}

bool g90_release_url(const char *version, char *out, size_t len)
{
    unsigned v[4];
    if (!version || !out || !g90_version(version, v)) return false;
    int n = snprintf(out, len, G90_OTA_BASE "refs/tags/%s/firmware/Tab5/%s/%s.g90",
                     version, version, version);
    return n > 0 && (size_t)n < len;
}
