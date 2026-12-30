// Offline protocol fixtures only. No live accounts, station logs or keys.
#include <assert.h>
#include <stdlib.h>
#include "feat/wsjtx_msg.h"
#include "adif/lotw_tq8.h"
#include "../main/adif/adif_rotate.c"

static void callsigns(void)
{
    // Worst-case escaped QRZ credentials and full HamQTH session and call.
    char enc_user[121], enc_pass[121];
    for (int i = 0; i < 40; i++) {
        strcpy(enc_user + 3*i, "%3B");
        strcpy(enc_pass + 3*i, "%20");
    }
    {
#include "qrz_agent.inc"
        assert(strstr(url, ";agent=RadHive-G90-Panadapter"));
    }
    {
        char s_hq_sid[64], call[] = "N0TEST00001";
        memset(s_hq_sid, 'a', 63);
        s_hq_sid[63] = 0;
#include "hamqth_agent.inc"
        assert(strstr(url, "&callsign=N0TEST00001&prg=RadHive-G90-Panadapter"));
    }
}

static void headers(void)
{
    assert(!strcmp(ROT_ARC_HEADER,
        "<ADIF_VER:5>3.1.4 <PROGRAMID:22>RadHive G90 Panadapter <EOH>\n"));
    rot_hdr_t h = {UINT32_MAX, UINT32_MAX}, parsed;
    char line[160];
    int n = rot_hdr_format(line, sizeof line, &h);
    assert(n > 0 && n < sizeof line && !strncmp(line, G90_ADIF_PREFIX, strlen(G90_ADIF_PREFIX)));
    rot_hdr_parse(line, n, &parsed);
    assert(parsed.archived == h.archived && parsed.arc_bytes == h.arc_bytes);
    // Check the exact bytes written by the earlier two families of releases.
    const char *headers[] = {
        "<ADIF_VER:5>3.1.4 <PROGRAMID:13>QMX-Panadapter ",
        "<ADIF_VER:5>3.1.4 <PROGRAMID:9>QRP-Atlas ",
        G90_ADIF_PREFIX
    };
    for (size_t i = 0; i < sizeof headers / sizeof *headers; ++i) {
        size_t len = snprintf(line, sizeof line, "%s<EOH>\n", headers[i]);
        for (size_t cut = 0; cut < len; cut++) assert(archive_header_length(line, cut) == 0);
        assert(archive_header_length(line, len) == len);
        strcat(line, "<CALL:6>N0TEST <EOR>\n");
        assert(archive_header_length(line, strlen(line)) == len);
        const char *tail = "<APP_QMXPAN_ARCHIVED:1>3 <APP_QMXPAN_ARCHIVE_BYTES:3>789 <EOH>\n";
        snprintf(line, sizeof line, "%s%s", headers[i], tail);
        rot_export_header(line, sizeof line);
        assert(!strncmp(line, G90_ADIF_PREFIX, strlen(G90_ADIF_PREFIX)));
        assert(!strcmp(line + strlen(G90_ADIF_PREFIX), tail));
    }
    strcpy(line, "unrelated file\n");
    assert(archive_header_length(line, strlen(line)) < 0);
    rot_export_header(line, sizeof line);
    assert(!strcmp(line, "unrelated file\n"));
}

static int fixture(void *ctx, const uint8_t *data, size_t n, uint8_t *out, size_t *size)
{
    (void)ctx;
    assert(data && n && *size);
    *size = 1;
    out[0] = 0;
    return 0;
}

typedef struct { char version[32]; } description_t;
static const description_t *esp_app_get_description(void)
{
    static const description_t version = {"v2.5.1-G90.30"};
    return &version;
}

static void uploads(void)
{
#include "lotw_ident.inc"
    lotw_station_t st = {.callsign="N0TEST", .dxcc="291",
        .cert_pem="-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"};
    lotw_qso_t q = {.call="N0CALL", .band="40M", .mode="FT4",
                    .qso_date="2026-12-30", .qso_time="14:00:00Z"};
    char err[128] = {0};
    char *tq8 = lotw_tq8_build(&st, &q, 1, ident, fixture, NULL, err, sizeof err);
    assert(tq8 && strstr(tq8, ">RadHive G90 Panadapter v2.5.1-G90.30 Lib:"));
    assert(!strcmp(G90_TQ8_FILENAME, "RadHive-G90-Panadapter.tq8"));
    free(tq8);
    uint8_t wire[1024] = {0};
    size_t n = wsjtx_msg_logged_adif(wire, sizeof wire, "<CALL:6>N0CALL <EOR>");
    assert(n > 42 && n < sizeof wire && wire[11] == 12 && wire[15] == 22);
    assert(!memcmp(wire + 16, "RadHive G90 Panadapter", 22));
    assert(!strcmp((char *)wire + 42, "\n<adif_ver:5>3.1.0\n<PROGRAMID:22>RadHive G90 Panadapter\n<EOH>\n<CALL:6>N0CALL <EOR>"));
}

int main(void)
{
    callsigns();
    headers();
    uploads();
    puts("PASS  QRZ, HamQTH, ADIF, legacy archive offsets, TQ8 identification and WSJT-X");
    return 0;
}
