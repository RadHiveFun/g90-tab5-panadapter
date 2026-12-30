// Replay the installed updater's radio and scheduler checks without hardware.
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

enum { FT8_TX_IDLE = 0, WSPR_TX_IDLE = 0 };
enum { IDLE, RADIO, TEXT, VOICE, JS8, FT_ARMED, FT_ACTIVE, QSO, BEACON,
       WSPR_ARMED, WSPR_ACTIVE, PSK, SSTV };
static int busy;
static bool pending, github, reserved;
static bool ota_update_from_github(void) { return github; }
static bool psk31_tx_keyed(void) { return busy == PSK; }
static bool sstv_tx_keyed(void) { return busy == SSTV; }
static bool ota_claim_local(void) { if (reserved) return false; return reserved=true; }
static void ota_release_job(void) { assert(reserved); reserved=false; }
static bool ota_update_reboot_pending(void) { return pending; }
static bool cat_radio_transmitting(void) { return busy == RADIO; }
static bool rtty_tx_keyed(void) { return busy == TEXT; }
static int voice_tx_sending(void) { return busy == VOICE ? 0 : -1; }
static bool js8_ftx_active(int *sent, int *total) {
    assert(!sent && !total);
    return busy == JS8;
}
static int ft8_tx_get_status(char *msg, size_t len, int *secs) {
    assert(!msg && !len && !secs);
    return busy == FT_ARMED ? 1 : busy == FT_ACTIVE ? 2 : FT8_TX_IDLE;
}
static bool ft8_qso_is_busy(char *other, size_t len) {
    assert(other && len);
    return busy == QSO;
}
static bool settings_get_wspr_tx_en(void) { return busy == BEACON; }
static int wspr_tx_get_status(char *msg, size_t len, int *secs) {
    assert(!msg && !len && !secs);
    return busy == WSPR_ARMED ? 1 : busy == WSPR_ACTIVE ? 2 : WSPR_TX_IDLE;
}
// Exercise the actual HTTP handler with an in-memory partition. Simulate
// reservations and flash activity here. tx.c tests the real playback lock.
typedef struct { size_t content_len; } httpd_req_t;
typedef struct { size_t size; } esp_partition_t;
typedef int esp_err_t;
static esp_partition_t running, target = {0x6d0000};
static bool boot_ready = true, held, quiet, paused, fs_lock, drained;
enum { OTA_IDLE, OTA_RUNNING, OTA_FAILED, OTA_DONE };
enum { CLAIM, RACE, NO_MEMORY, BAD_IMAGE, SUCCESS };
static int state, percent, scenario;
#define ota_update_local_request(req) true
#define esp_ota_get_next_update_partition(start) (&target)
#define esp_ota_get_running_partition() (&running)
#define esp_ota_get_boot_partition() (&running)
#define reject(req, status, msg) atoi(status)
#define publish(next, why, version) (state = (next))
#define heap_caps_malloc(n, caps) (scenario==NO_MEMORY ? NULL : malloc(n))
#define ESP_LOGW(...) ((void)0)
#define httpd_resp_set_type(req, type) ((void)0)
#define httpd_resp_sendstr(req, msg) 200
static bool audio_tx_hold_for_update(void) {
    assert(!held);
    if (scenario == RACE) busy = FT_ARMED;
    held = scenario != CLAIM;
    return held;
}
static void audio_tx_release_update(void) { assert(held); held = false; }
static void net_quiet_hold(void) { assert(held && !quiet); quiet = true; }
static void net_quiet_release(void) { assert(quiet && !fs_lock); quiet = false; }
static void webserver_ws_set_paused(bool on) { paused = on; }
static void spiffs_guard_take(void) { assert(quiet && !fs_lock); fs_lock = true; }
static void spiffs_guard_give(void) { assert(fs_lock); fs_lock = false; drained = true; }
typedef struct { httpd_req_t *upload; const void *release; void *client; } ota_source_t;
static const char *install(ota_source_t *src, const esp_partition_t *slot, uint8_t *buf) {
    httpd_req_t *req=src->upload;
    assert(req && slot == &target && buf && held && quiet && paused && drained && !fs_lock);
    if (scenario == BAD_IMAGE) return "invalid";
    state = OTA_DONE;
    return NULL;
}
#define mbedtls_sha256_init(...) abort()
#define mbedtls_sha256_starts(...) (abort(),1)
#define mbedtls_sha256_free(...) abort()
#define esp_http_client_cleanup(...) abort()
#define ota_open_github(...) (abort(),NULL)
#define g90_release_url(ver,url,len) ((void)(url),abort(),false)
#include "ota_idle.inc"

int main(void) {
    github = pending = true;
    assert(!ota_update_restart_allowed());
    github = false;
    for (busy = IDLE; busy <= SSTV; ++busy) {
        assert(ota_radio_idle() == (busy == IDLE));
        pending = false;
        assert(!ota_update_restart_allowed());
        pending = true;
        assert(ota_update_restart_allowed() == (busy == IDLE));
    }
    puts("PASS  OTA and restart guard rejects PTT, text, voice, JS8, FT, QSO and WSPR commitments");
    httpd_req_t req = {1024};
    reserved=true;
    assert(ota_update_upload(&req)==409);
    reserved=false;
    for (scenario = CLAIM; scenario <= SUCCESS; ++scenario) {
        state = OTA_IDLE;
        busy = IDLE;
        drained = false;
        int result = ota_update_upload(&req);
        assert(result == (scenario <= RACE ? 409 : scenario == SUCCESS ? 200 : 400));
        assert(drained == (scenario >= NO_MEMORY));
        assert(!reserved && !paused && !quiet && !fs_lock && held == (scenario == SUCCESS));
    }
    puts("PASS  OTA admission race, SPIFFS drain, allocation and image failures, hold through reboot");
}
