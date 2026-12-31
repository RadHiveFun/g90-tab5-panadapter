#include "net/g90_ota_format.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    uint8_t hdr[OTA_ENVELOPE] = "G90OTA1";
    uint8_t app[OTA_PREFIX] = { [0] = 0xe9, [12] = 0x12, [23] = 1 };
    uint32_t bytes = 5346352;
    memcpy(hdr + 8, &bytes, 4);
    hdr[44] = 71;
    memcpy(app + 32, "\x32\x54\xcd\xab", 4);
    strcpy((char *)app + 80, "tab5_g90_rx");
    char *candidate = (char *)app + 48;
    const char *running = "v2.4.0-G90.13";
    const uint8_t elf[32] = {1};
#define CHECK() g90_manifest_check(hdr, app, bytes, 0x6d0000, running, elf)
    strcpy(candidate, running);
    assert(CHECK());
    app[176] = 1;
    assert(!CHECK());
    const char *bad[] = {"v2.4.0-G90.12", "v2.3.99-G90.999", "v2.4.0-KX3.14",
                         "v2.4.0", "v2.4.0-G90.014", "v2.4.0-G90.14x", "v2.4.0-G90.100000"};
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        strcpy(candidate, bad[i]);
        assert(CHECK());
    }
    memset(candidate, '9', 32);
    assert(CHECK());
    running = "v2.5.1-G90.30";
    strcpy(candidate, "v2.5.1-G90-r31");
    assert(CHECK()); // Display label is not a valid signed descriptor.
    strcpy(candidate, "v2.5.1-G90.31");
    assert(!CHECK());
    running = "v2.5.1-G90.29";
    strcpy(candidate, "v2.5.1-G90.30");
    assert(!CHECK());
    strcpy(candidate, "v2.5.1-G90.28");
    assert(CHECK());
    running = "v2.5.1-G90.28";
    strcpy(candidate, "v2.5.1-G90.29");
    assert(!CHECK());
    strcpy(candidate, "v2.5.1-G90.27");
    assert(CHECK());
    running = "v2.5.1-G90.27";
    strcpy(candidate, "v2.5.1-G90.28");
    assert(!CHECK());
    assert(!g90_version_allowed(running, candidate, false));
    running = "v2.4.0-G90.26";
    strcpy(candidate, "v2.5.1-G90.27");
    assert(!CHECK());
    running = "v2.5.1-G90.27";
    strcpy(candidate, "v2.4.0-G90.26");
    assert(CHECK());
    running = "v2.4.0-G90.13";
    strcpy(candidate, "v2.5.0-G90.1");
    assert(!CHECK());
    strcpy(candidate, "v2.4.0-G90.14");
    assert(!CHECK());
    assert(g90_manifest_check(hdr, app, bytes, bytes - 1, running, elf));
    unsigned offsets[] = {0, 12, 13, 23, 32, 80};
    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        app[offsets[i]] ^= 1;
        assert(CHECK());
        app[offsets[i]] ^= 1;
    }
    hdr[44] = 73;
    assert(CHECK());
    hdr[44] = 71;
    hdr[127] = 1;
    assert(CHECK());
    hdr[127] = 0;
    hdr[8] ^= 1;
    assert(CHECK());
    puts("PASS  OTA manifest, version ordering, same ELF, lengths, chip and project");
}
