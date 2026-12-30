// Match KX3's native check schedule and two explicit confirmations.
// The HTTP server can reserve the writer independently for a signed LAN file.
#include "update_check.h"
#include "ota_internal.h"
#include "ota_update.h"
#include "net_quiet.h"
#include "bg_feed_gate.h"
#include "wifi.h"
#include "ui/reader_view.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#if !CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error G90 OTA requires bootloader rollback
#endif

#define CHECK_DELAY_US (30LL * 1000000)
#define CHECK_PERIOD_US (6LL * 3600 * 1000000)
#define RETRY_US (10LL * 60 * 1000000)
#define BLOCK 4096
#define STACK_BYTES 10240
static StackType_t stack[STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t tcb;
static TaskHandle_t worker;
static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;

typedef enum { NONE, CHECK, DOWNLOAD, INSTALL } request_t;
static request_t request;
static g90_release_t offer;
static bool checking, available, installing;
static const char *check_error;
static bool occupied;

bool ota_claim_local(void)
{
    portENTER_CRITICAL(&mux);
    bool ok = !occupied && !checking && request == NONE;
    if (ok) occupied = true;
    portEXIT_CRITICAL(&mux);
    return ok;
}

void ota_release_job(void)
{
    portENTER_CRITICAL(&mux);
    occupied = installing = false;
    portEXIT_CRITICAL(&mux);
}

// Explicit open/fetch/read so 3xx responses never reach another origin.
// Length-limited reads below also handle GitHub's chunked responses.
esp_http_client_handle_t ota_open_github(const char *url, uint32_t expected)
{
    esp_http_client_config_t cfg = {
        .url = url, .timeout_ms = 15000, .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true, .buffer_size = BLOCK,
        .user_agent = "RadHive-G90-Tab5-Updater"
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        int64_t n = esp_http_client_fetch_headers(c);
        if (esp_http_client_get_status_code(c) == 200 &&
            ((n > 0 && (expected ? n == expected : n <= G90_MANIFEST_MAX)) ||
             (n == 0 && esp_http_client_is_chunked_response(c)))) return c;
    }
    esp_http_client_cleanup(c);
    return NULL;
}

static const char *check_feed(g90_release_t *release, bool *newer)
{
    if (!wifi_is_connected()) return "Connect to Wi-Fi to check for updates.";
    if (net_quiet_active() || !ota_radio_idle()) return "Finish sending or the QSO and turn WSPR TX off.";
    esp_http_client_handle_t c = ota_open_github(G90_OTA_FEED, 0);
    if (!c) return "Cannot reach the G90 feed. Check Wi-Fi and UTC.";
    char body[G90_MANIFEST_MAX + 1];
    int n = 0;
    const int64_t deadline = esp_timer_get_time() + 30000000LL;
    while (n < (int)sizeof(body) && esp_timer_get_time() < deadline) {
        int got = esp_http_client_read(c, body + n, sizeof(body) - n);
        if (got < 0) { n = -1; break; }
        if (!got) break;
        n += got;
    }
    bool ok = n > 0 && n <= G90_MANIFEST_MAX && esp_http_client_is_complete_data_received(c);
    esp_http_client_cleanup(c);
    if (!ok || !g90_release_parse(body, n, esp_app_get_description()->version, release, newer))
        return "Cannot verify the G90 release list.";
    return NULL;
}

// One iteration per timer tick or explicit request. Only this worker owns
// the deadline, so reconnects never race checks or an active download.
static void poll_once(void)
{
    static int64_t next;
    bool online = wifi_is_connected();
    int64_t now = esp_timer_get_time();
    if (!online) next = 0;
    else if (!next) next = now + CHECK_DELAY_US;
    bool due = online && now >= next && !net_quiet_active() && !bg_feed_gate_active() && ota_radio_idle();
    ota_state_t state = ota_update_get_state(NULL, NULL, 0);
    portENTER_CRITICAL(&mux);
    request_t action = request;
    request = NONE;
    if (action == NONE && due && !occupied && state != OTA_DONE && state != OTA_RUNNING) {
        action = CHECK;
        checking = true;
    }
    portEXIT_CRITICAL(&mux);
    if (action == NONE) return;
    if (action != CHECK) {
        ota_run_github(&offer, action == INSTALL);
        ota_release_job();
        return;
    }
    g90_release_t found = {0};
    bool newer = false;
    const char *error = check_feed(&found, &newer);
    ota_clear_failure();
    next = esp_timer_get_time() + (error ? RETRY_US : CHECK_PERIOD_US);
    portENTER_CRITICAL(&mux);
    check_error = error;
    checking = false;
    available = !error && newer;
    if (!error) offer = found;
    else memset(&offer, 0, sizeof(offer));
    portEXIT_CRITICAL(&mux);
    reader_view_set_update_available(!error && newer ? found.version : "");
}

static void poll_task(void *unused)
{
    (void)unused;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        poll_once();
    }
}

void update_check_start(void)
{
    if (worker) return;
    // Flash calls must run on an internal stack. Do not reuse the upstream
    // PSRAM poller's stack for the worker that writes the inactive slot.
    worker = xTaskCreateStaticPinnedToCore(poll_task, "g90_update", sizeof(stack),
                                         NULL, tskIDLE_PRIORITY + 2, stack, &tcb, 1);
    if (!worker) {
        portENTER_CRITICAL(&mux);
        check_error = "Updater unavailable. Restart the Tab5.";
        portEXIT_CRITICAL(&mux);
    }
}

void update_check_now(void)
{
    ota_state_t state = ota_update_get_state(NULL, NULL, 0);
    portENTER_CRITICAL(&mux);
    bool ok = worker && !occupied && !checking && state != OTA_RUNNING && state != OTA_DONE;
    if (ok) { checking = true; request = CHECK; }
    portEXIT_CRITICAL(&mux);
    if (ok) xTaskNotifyGive(worker);
}

static bool submit(request_t action, const char *shown, char *err, size_t len)
{
    const char *why = NULL;
    if (net_quiet_active() || !ota_radio_idle()) why = "Finish sending or the QSO and turn WSPR TX off.";
    else if (action == DOWNLOAD && !wifi_is_connected()) why = "Connect to Wi-Fi first.";
    char staged[32];
    ota_update_get_target_version(staged, sizeof staged);
    ota_state_t state = ota_update_get_state(NULL, NULL, 0);
    bool github = ota_update_from_github();
    portENTER_CRITICAL(&mux);
    if (!why) {
        if (!worker || checking || occupied || request != NONE || state == OTA_RUNNING)
            why = "Updater busy. Try again shortly.";
        else if (!shown || !available || strcmp(shown, offer.version) ||
                 (action == INSTALL ? (!github || state != OTA_DONE || strcmp(shown, staged))
                                    : state != OTA_IDLE))
            why = "Offer changed. Check for updates again.";
        else {
            occupied = true;
            request = action;
            installing = action == INSTALL;
        }
    }
    portEXIT_CRITICAL(&mux);
    if (why) { snprintf(err, len, "%s", why); return false; }
    xTaskNotifyGive(worker);
    return true;
}

bool g90_ota_download(const char *shown, char *err, size_t len)
{
    return submit(DOWNLOAD, shown, err, len);
}

bool g90_ota_install(const char *shown, char *err, size_t len)
{
    return submit(INSTALL, shown, err, len);
}

#define SNAPSHOT(expr) do { portENTER_CRITICAL(&mux); result = (expr); portEXIT_CRITICAL(&mux); } while (0)
bool update_check_available(void) { bool result; SNAPSHOT(available); return result; }
bool update_check_in_progress(void) { bool result; SNAPSHOT(checking); return result; }
bool g90_ota_installing(void) { bool result; SNAPSHOT(installing); return result; }
const char *g90_ota_check_error(void) { const char *result; SNAPSHOT(check_error); return result; }
void update_check_get_latest(char *out, int len)
{
    if (!out || len <= 0) return;
    g90_release_t copy;
    portENTER_CRITICAL(&mux); copy = offer; portEXIT_CRITICAL(&mux);
    snprintf(out, len, "%s", copy.version);
}
