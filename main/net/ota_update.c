// One signed application writer for LAN uploads and confirmed GitHub pulls.
#include "ota_internal.h"
#include "display.h"
#include "esp_system.h"
#include "feat/psk31_tx.h"
#include "feat/sstv_tx.h"
#include "ota_update.h"
#include "g90_ota_format.h"
#include "g90_ota_key.h"
#include "audio/audio.h"
#include "cat.h"
#include "dsp.h"
#include "ft8_qso.h"
#include "ft8_tx.h"
#include "js8_ftx.h"
#include "wspr_tx.h"
#include "rtty_tx.h"
#include "feat/voice_tx.h"
#include "storage/settings.h"
#include "net_quiet.h"
#include "webserver_ws.h"
#include "util/net_guard.h"
#include "util/net_ifaddr.h"
#include "util/spiffs_guard.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "g90_ota";
static atomic_int state, percent;
static atomic_uint failures;
static atomic_bool boot_ready, github;
// Only the serialized worker sees this pointer. Never saved across reset.
static const esp_partition_t *staged;

bool ota_update_from_github(void) { return github; }
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static char target[32];
static const char *failure;

static void publish(ota_state_t next, const char *reason, const char *version)
{
    portENTER_CRITICAL(&status_lock);
    failure = reason;
    if (version) memcpy(target, version, sizeof target);
    else target[0] = 0;
    if (next == OTA_FAILED) ++failures;
    state = next;
    portEXIT_CRITICAL(&status_lock);
}

ota_state_t ota_update_get_state(int *pct, char *msg, size_t n)
{
    portENTER_CRITICAL(&status_lock);
    ota_state_t current = state;
    const char *why = failure;
    if (pct) *pct = percent;
    portEXIT_CRITICAL(&status_lock);
    if (msg && n) snprintf(msg, n, "%s", why ? why : "");
    return current;
}

void ota_update_get_target_version(char *out, size_t n)
{
    if (!out || !n) return;
    char version[32];
    portENTER_CRITICAL(&status_lock);
    memcpy(version, target, sizeof version);
    portEXIT_CRITICAL(&status_lock);
    snprintf(out, n, "%s", version);
}

uint32_t ota_update_get_fail_seq(void) { return failures; }
bool ota_update_reboot_pending(void) { return state == OTA_DONE; }

void ota_update_mark_valid(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (!run) return;
    esp_err_t err = esp_ota_get_state_partition(run, &st);
    if (err == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        err = esp_ota_mark_app_valid_cancel_rollback();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Cannot confirm first boot: %s", esp_err_to_name(err));
            return;
        }
        ESP_LOGI(TAG, "Confirmed first boot of %s", run->label);
    }
    boot_ready = true;
    ESP_LOGI(TAG, "Signed updates ready, running %s on %s",
             esp_app_get_description()->version, run->label);
}

// Independent of the optional radio-control subnet switch. Require a local
// peer, the Tab5's own IPv4 Host and a non-simple request from the browser.
bool ota_update_local_request(httpd_req_t *req)
{
    struct sockaddr_storage peer;
    socklen_t n = sizeof peer;
    uint32_t ours, mask, remote;
    if (!net_own_ipv4(&ours, &mask) ||
        getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&peer, &n)) return false;
    if (peer.ss_family == AF_INET) {
        remote = ntohl(((struct sockaddr_in *)&peer)->sin_addr.s_addr);
    } else if (peer.ss_family == AF_INET6) {
        const uint8_t *ip = (const uint8_t *)&((struct sockaddr_in6 *)&peer)->sin6_addr;
        static const uint8_t mapped[12] = { [10] = 0xff, [11] = 0xff };
        if (memcmp(ip, mapped, 12)) return false;
        memcpy(&remote, ip + 12, 4);
        remote = ntohl(remote);
    } else return false;
    if (!net_tx_peer_allowed(remote, ours, mask)) return false;
    char expected[40], host[32], marker[4], origin[40];
    snprintf(expected, sizeof expected, "http://%u.%u.%u.%u", (unsigned)(ours >> 24),
             (unsigned)(ours >> 16 & 255), (unsigned)(ours >> 8 & 255), (unsigned)(ours & 255));
    if (httpd_req_get_hdr_value_str(req, "X-G90-OTA", marker, sizeof marker) != ESP_OK ||
        strcmp(marker, "1") || httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) != ESP_OK ||
        strcmp(host, expected + 7)) return false;
    if (httpd_req_get_hdr_value_len(req, "Origin") &&
        (httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof origin) != ESP_OK ||
         strcmp(origin, expected))) return false;
    return true;
}

bool ota_radio_idle(void)
{
    char other[32];
    return !cat_radio_transmitting() && !rtty_tx_keyed() && !sstv_tx_keyed() &&
           !psk31_tx_keyed() && voice_tx_sending() < 0 &&
           !js8_ftx_active(NULL, NULL) &&
           ft8_tx_get_status(NULL, 0, NULL) == FT8_TX_IDLE &&
           !ft8_qso_is_busy(other, sizeof other) && !settings_get_wspr_tx_en() &&
           wspr_tx_get_status(NULL, 0, NULL) == WSPR_TX_IDLE;
}

bool ota_update_restart_allowed(void)
{
    return ota_update_reboot_pending() && !ota_update_from_github() && ota_radio_idle();
}

static bool signature_ok(const uint8_t *hdr, const uint8_t *prefix)
{
    uint8_t signed_data[OTA_META + OTA_PREFIX], hash[32];
    memcpy(signed_data, hdr, OTA_META);
    memcpy(signed_data + OTA_META, prefix, OTA_PREFIX);
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool valid = mbedtls_sha256(signed_data, sizeof signed_data, hash, 0) == 0 &&
                 mbedtls_pk_parse_public_key(&key, g90_ota_key, sizeof g90_ota_key) == 0 &&
                 mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof hash,
                                   hdr + 45, hdr[44]) == 0;
    mbedtls_pk_free(&key);
    return valid;
}

void ota_clear_failure(void)
{
    if (state == OTA_FAILED) {
        github = false;
        publish(OTA_IDLE, NULL, NULL);
    }
}

typedef struct {
    httpd_req_t *upload;
    const g90_release_t *release;
    esp_http_client_handle_t client;
    mbedtls_sha256_context package;
} ota_source_t;

static bool receive_exact(ota_source_t *src, uint8_t *dst, size_t n, int64_t deadline, bool signed_body)
{
    unsigned timeouts = 0;
    while (n) {
        if (esp_timer_get_time() > deadline) return false;
        int got = src->upload ? httpd_req_recv(src->upload, (char *)dst, n)
                              : esp_http_client_read(src->client, (char *)dst, n);
        // SDIO packet loss can delay retransmission past one 2 s read.
        if (src->upload && got == HTTPD_SOCK_ERR_TIMEOUT && signed_body && ++timeouts <= 2) continue;
        if (got <= 0) return false;
        if (src->release && mbedtls_sha256_update(&src->package, dst, got)) return false;
        timeouts = 0;
        dst += got;
        n -= got;
    }
    return true;
}

static bool quiet_for_verify(void)
{
    dsp_set_transfer_quiet(true);
    for (int i = 0; i < 200; ++i) {
        if (dsp_transfer_quiet_settled()) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

static const char *install(ota_source_t *src, const esp_partition_t *slot, uint8_t *buf)
{
    const g90_release_t *release = src->release;
    const size_t size = (release ? release->size : src->upload->content_len) - OTA_ENVELOPE;
    const int64_t header_deadline = esp_timer_get_time() + (release ? 30000000LL : 5000000LL);
    uint8_t hdr[OTA_ENVELOPE];
    if (!receive_exact(src, hdr, sizeof hdr, header_deadline, false) ||
        !receive_exact(src, buf, OTA_PREFIX, header_deadline, false)) return "Incomplete update header";
    const esp_app_desc_t *run = esp_app_get_description();
    const char *why = g90_manifest_check(hdr, buf, size, slot->size, run->version, run->app_elf_sha256);
    if (why) return why;
    if (!signature_ok(hdr, buf)) return "Invalid G90 update signature";
    // Allow the full slot at the ~9 KB/s seen on slower Tab5 Wi-Fi links.
    const int64_t deadline = esp_timer_get_time() + 900000000LL;
    char version[32];
    memcpy(version, buf + 48, sizeof version);
    if (release && (strcmp(version, release->version) ||
                    !g90_version_allowed(version, run->version, false)))
        return "Signed version does not match the GitHub offer";
    if (!ota_radio_idle()) return "Radio busy. Update cancelled";
    publish(OTA_RUNNING, NULL, version);
    ESP_LOGI(TAG, "Signed %s, %u bytes to %s", version, (unsigned)size, slot->label);

    esp_ota_handle_t handle;
    if (esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK)
        return "Cannot open the inactive app slot";
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    if (mbedtls_sha256_starts(&sha, 0)) why = "Cannot start image digest";
    size_t buffered = OTA_PREFIX;
    for (size_t sent = 0; !why && sent < size;) {
        size_t n = size - sent > 4096 ? 4096 : size - sent;
        if (!receive_exact(src, buf + buffered, n - buffered, deadline, true)) {
            why = "Transfer interrupted or timed out";
            break;
        }
        if (!ota_radio_idle()) {
            why = "Radio transmission detected";
            break;
        }
        if (mbedtls_sha256_update(&sha, buf, n) || esp_ota_write(handle, buf, n) != ESP_OK) {
            why = "Writing the inactive app slot failed";
            break;
        }
        sent += n;
        buffered = 0;
        percent = (int)(sent * 98 / size);
        vTaskDelay(pdMS_TO_TICKS(4));
    }
    uint8_t hash[32];
    if (!why && (mbedtls_sha256_finish(&sha, hash) || memcmp(hash, hdr + 12, sizeof hash)))
        why = "G90 firmware digest mismatch";
    mbedtls_sha256_free(&sha);
    if (release) {
        char extra;
        if (!why && (esp_http_client_read(src->client, &extra, 1) != 0 ||
                     !esp_http_client_is_complete_data_received(src->client) ||
                     mbedtls_sha256_finish(&src->package, hash) ||
                     memcmp(hash, release->sha256, sizeof hash)))
            why = "GitHub package length or SHA-256 mismatch";
        esp_http_client_cleanup(src->client);
        src->client = NULL;
    }
    if (why) {
        esp_ota_abort(handle);
        return why;
    }

    percent = 99;
    if (!quiet_for_verify() || !ota_radio_idle()) {
        esp_ota_abort(handle);
        dsp_set_transfer_quiet(false);
        return "Receiver busy. Update cancelled";
    }
    // Both IDF calls verify the app. Yield between the two flash scans.
    esp_err_t err = esp_ota_end(handle);
    vTaskDelay(pdMS_TO_TICKS(30));
    if (err != ESP_OK) why = "ESP-IDF rejected this application";
    else if (!ota_radio_idle()) why = "Radio busy. Update cancelled";
    else if (release) staged = slot;  // Boot selection requires a second native press.
    else if (esp_ota_set_boot_partition(slot) != ESP_OK) why = "Cannot select the verified app";
    dsp_set_transfer_quiet(false);
    if (why) return why;
    percent = 100;
    publish(OTA_DONE, NULL, version);
    ESP_LOGI(TAG, "%s verified on %s, awaiting operator restart", version, slot->label);
    return NULL;
}

static esp_err_t reject(httpd_req_t *req, const char *status, const char *reason)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Connection", "close");
    httpd_resp_sendstr(req, reason);
    return ESP_FAIL; // do not parse an unread request body as the next request
}

static const char *transfer(ota_source_t *src, const esp_partition_t *slot)
{
    net_quiet_hold();
    webserver_ws_set_paused(true);
    // Drain any diagnostic flush that started before the OTA hold. Do not
    // hold the filesystem mutex while waiting for data from the network.
    spiffs_guard_take();
    spiffs_guard_give();
    const char *why = NULL;
    uint8_t *buf = heap_caps_malloc(4096, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf) why = "Insufficient memory for update";
    else if (src->release) {
        char url[224];
        mbedtls_sha256_init(&src->package);
        if (!g90_release_url(src->release->version, url, sizeof url) ||
            mbedtls_sha256_starts(&src->package, 0) ||
            !(src->client = ota_open_github(url, src->release->size)))
            why = "Cannot open the tagged G90 download";
        else why = install(src, slot, buf);
        if (src->client) esp_http_client_cleanup(src->client);
        mbedtls_sha256_free(&src->package);
    } else why = install(src, slot, buf);
    free(buf);
    webserver_ws_set_paused(false);
    net_quiet_release();
    return why;
}

static esp_err_t upload_locked(httpd_req_t *req)
{
    if (!ota_update_local_request(req))
        return reject(req, "403 Forbidden", "Open the Tab5 IP address on its local network");
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (!boot_ready || !slot || slot == esp_ota_get_running_partition() ||
        esp_ota_get_boot_partition() != esp_ota_get_running_partition() ||
        state == OTA_RUNNING || state == OTA_DONE)
        return reject(req, "409 Conflict", "Update unavailable or restart pending");
    if (req->content_len < OTA_ENVELOPE + OTA_PREFIX + 32 ||
        req->content_len - OTA_ENVELOPE > slot->size)
        return reject(req, "400 Bad Request", "Invalid G90 update size");
    if (!ota_radio_idle() || !audio_tx_hold_for_update())
        return reject(req, "409 Conflict", "Finish any transmission or QSO and turn WSPR TX off");
    // A scheduler can arm between the first check and the playback lock.
    if (!ota_radio_idle()) {
        audio_tx_release_update();
        return reject(req, "409 Conflict", "Radio busy. Update cancelled");
    }
    github = false;
    percent = 0;
    publish(OTA_RUNNING, NULL, NULL);
    ota_source_t src = { .upload = req };
    const char *why = transfer(&src, slot);
    if (why) {
        ESP_LOGW(TAG, "Update refused: %s", why);
        publish(OTA_FAILED, why, NULL);
        audio_tx_release_update();
        return reject(req, "400 Bad Request", why);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true,\"restart_required\":true}");
}

esp_err_t ota_update_upload(httpd_req_t *req)
{
    if (!ota_claim_local()) return reject(req, "409 Conflict", "Updater busy. Try again shortly");
    esp_err_t result = upload_locked(req);
    ota_release_job();
    return result;
}

static const char *activate(const esp_partition_t *slot)
{
    net_quiet_hold();
    webserver_ws_set_paused(true);
    const char *why = "Receiver busy. Check again when idle";
    if (quiet_for_verify() && ota_radio_idle()) {
        why = "Could not select the verified G90 update";
        if (esp_ota_set_boot_partition(slot) == ESP_OK) {
            display_set_brightness(0);
            vTaskDelay(pdMS_TO_TICKS(80));
            esp_restart();
        }
    }
    dsp_set_transfer_quiet(false);
    webserver_ws_set_paused(false);
    net_quiet_release();
    return why;
}

void ota_run_github(const g90_release_t *release, bool installing)
{
    // Revalidate after queueing. Never take over a pending local upload.
    char shown[32];
    ota_update_get_target_version(shown, sizeof shown);
    if (installing ? (state != OTA_DONE || !github || strcmp(shown, release->version))
                   : state != OTA_IDLE) return;
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *run = esp_ota_get_running_partition();
    bool held = false;
    const char *why;
    github = true;
    percent = installing ? 100 : 0;
    publish(OTA_RUNNING, NULL, release->version);
    if (!boot_ready || !slot || !run || run == slot || esp_ota_get_boot_partition() != run ||
        release->size < OTA_ENVELOPE + OTA_PREFIX + 32 ||
        release->size - OTA_ENVELOPE > slot->size || (installing && staged != slot))
        why = "Update slot unavailable. Check again";
    else if (!ota_radio_idle() || !(held = audio_tx_hold_for_update()) || !ota_radio_idle())
        why = "Radio busy. Finish sending and check again";
    else if (installing) why = activate(staged);
    else {
        ota_source_t src = { .release = release };
        why = transfer(&src, slot);
    }
    if (held) audio_tx_release_update();
    if (why) {
        staged = NULL;
        ESP_LOGW(TAG, "GitHub update stopped: %s", why);
        publish(OTA_FAILED, why, NULL);
    }
}
