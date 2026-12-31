// Exercise the production worker, release parser, key-up interlock and boot
// confirmation on a host. No network, flash, power control or serial devices.
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include "g90_ota_format.h"
typedef int esp_err_t;
typedef struct { size_t content_len; } httpd_req_t;
#include "g90_release.h"
#include "ota_update.h"
#include "update_check.h"
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
typedef CC_SHA256_CTX mbedtls_sha256_context;
#define SHA_INIT CC_SHA256_Init
#define SHA_UPDATE CC_SHA256_Update
#define SHA_FINAL CC_SHA256_Final
#else
#include <openssl/sha.h>
typedef SHA256_CTX mbedtls_sha256_context;
#define SHA_INIT SHA256_Init
#define SHA_UPDATE SHA256_Update
#define SHA_FINAL SHA256_Final
#endif
#define mbedtls_sha256_init(x) ((void)0)
#define mbedtls_sha256_starts(x,y) (!SHA_INIT(x))
#define mbedtls_sha256_update(x,y,z) (!SHA_UPDATE(x,y,z))
#define mbedtls_sha256_finish(x,y) (!SHA_FINAL(y,x))
#define mbedtls_sha256_free(x) ((void)0)
#define ESP_OK 0
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
#define vTaskDelay(x) ((void)0)
#define taskENTER_CRITICAL(x) ((void)0)
#define taskEXIT_CRITICAL(x) ((void)0)
#define portENTER_CRITICAL taskENTER_CRITICAL
#define portEXIT_CRITICAL taskEXIT_CRITICAL
#define portMUX_INITIALIZER_UNLOCKED 0
#define xTaskCreateStaticPinnedToCore(f,n,s,a,p,b,t,c) ((void)f,(void)b,(void)t,1)
#define xTaskNotifyGive(x) ((void)0)
#define ulTaskNotifyTake(x,y) abort()
#define heap_caps_malloc(n,c) malloc(n)
#define OTA_WITH_SEQUENTIAL_WRITES -1
typedef int esp_err_t, esp_ota_handle_t, esp_ota_img_states_t, StaticTask_t, TaskHandle_t, portMUX_TYPE;
typedef uint8_t StackType_t;
static bool online, overlay, qso, wspr, s_g90_transmitting, s_g90_update_held, sstv;
static bool paused, quiet, dsp, fail_verify, fail_flash, fail_boot, fail_dsp, inject_tx;
static int64_t now;
static int begun, aborted, verified, selected, rebooted, marked, rx_checks, downloads;
static int voice = -1, ft8;
#define ESP_OTA_IMG_PENDING_VERIFY 1
static int boot_state;
static int esp_ota_mark_app_valid_cancel_rollback(void) { ++marked; return ESP_OK; }
static int esp_ota_get_state_partition(const void *p, int *st) { *st=boot_state; return ESP_OK; }
#define FT8_TX_IDLE 0
#define WSPR_TX_IDLE 0
#define cat_radio_transmitting() s_g90_transmitting
#define ft8_tx_get_status(...) ft8
#define ft8_qso_is_busy(...) qso
#define wspr_tx_get_status(...) wspr
#define js8_ftx_active(...) false
#define rtty_tx_keyed() false
#define sstv_tx_keyed() sstv
#define psk31_tx_keyed() false
#define voice_tx_sending() voice
#define settings_get_wspr_tx_en() false
static bool wifi_is_connected(void) { return online; }
#define bg_feed_gate_active() overlay
static int64_t esp_timer_get_time(void) { return now; }
#define net_quiet_active() quiet
#define net_quiet_hold() (quiet=true)
#define net_quiet_release() (quiet=false)
#define webserver_ws_set_paused(v) (paused=(v))
#define dsp_set_transfer_quiet(v) (dsp=(v))
#define dsp_transfer_quiet_settled() (dsp && !fail_dsp)
#define display_set_brightness(v) assert((v)==0 && selected)
#define esp_restart() (++rebooted)
typedef struct { const char *version; uint8_t app_elf_sha256[32]; } esp_app_desc_t;
static esp_app_desc_t app_desc;
#define esp_app_get_description() (&app_desc)
static char banner[40], tag_url[224], why[120];
static void reader_view_set_update_available(const char *v) { strcpy(banner,v); }

static uint8_t *package, *feed;
static uint8_t authenticated[OTA_ENVELOPE+OTA_PREFIX];
static size_t package_size, feed_size, written, remaining, cursor, truncate_by, trailing;
static bool chunked;
static int http_code = 200;
typedef struct { uint32_t address, size; } esp_partition_t;
static esp_partition_t slots[2]={{65536,0x800000},{0x930000,0x6d0000}};
static int active;
#define esp_ota_get_next_update_partition(x) (&slots[1-active])
#define esp_ota_get_running_partition() (&slots[active])
#define esp_ota_get_boot_partition() (&slots[active])
#define ESP_LOGI(...) ((void)0)
#define ESP_FAIL -1
#define HTTPD_SOCK_ERR_TIMEOUT -11
#define httpd_resp_set_type(...) ((void)0)
#define httpd_resp_sendstr(...) 200
#define reject(req, status, reason) atoi(status)
#define ota_update_local_request(req) true
#define spiffs_guard_take() assert(quiet)
#define spiffs_guard_give() assert(quiet)
static bool audio_tx_hold_for_update(void) {
    assert(!s_g90_update_held);
    return s_g90_update_held=true;
}
static void audio_tx_release_update(void) {
    assert(s_g90_update_held);
    s_g90_update_held=false;
}
static bool signature_ok(const uint8_t *hdr, const uint8_t *prefix) {
    return !memcmp(authenticated,hdr,OTA_ENVELOPE) &&
           !memcmp(authenticated+OTA_ENVELOPE,prefix,OTA_PREFIX);
}
static void do_restart(void) { abort(); }
static int esp_ota_begin(const esp_partition_t *slot, int mode, int *handle) {
    assert(slot==&slots[1-active] && mode==OTA_WITH_SEQUENTIAL_WRITES);
    assert(s_g90_update_held && quiet && paused && !dsp);
    begun++; written=0; *handle=17; return 0;
}
static int esp_ota_write(int h, const void *data, size_t n) {
    assert(h==17 && s_g90_update_held && written+n<=slots[1-active].size);
    assert(!memcmp(data,package+OTA_ENVELOPE+written,n));
    if (fail_flash) return -1;
    if (inject_tx) s_g90_transmitting=true;
    written+=n; return 0;
}
static void esp_ota_abort(int h) { assert(h==17); aborted++; }
static int esp_ota_end(int h) {
    assert(h==17 && dsp && written+OTA_ENVELOPE==package_size);
    verified++; return fail_verify?-1:0;
}
static int esp_ota_set_boot_partition(const esp_partition_t *p) {
    assert(p==&slots[1-active] && s_g90_update_held && dsp && verified);
    if (fail_boot) return -1;
    ++selected; return 0;
}

typedef struct { const char *url,*user_agent; int timeout_ms,crt_bundle_attach,disable_auto_redirect,buffer_size; } esp_http_client_config_t;
typedef uint8_t *esp_http_client_handle_t;
#define esp_crt_bundle_attach 42
static uint8_t *esp_http_client_init(esp_http_client_config_t *cfg) {
    assert(cfg->disable_auto_redirect && cfg->crt_bundle_attach==42 && online);
    cursor=0;
    if (!strcmp(cfg->url,"https://raw.githubusercontent.com/RadHiveFun/g90-tab5-panadapter/main/firmware/latest.json")) {
        rx_checks++; remaining=feed_size; return feed;
    }
    assert(!strcmp(cfg->url,tag_url) && s_g90_update_held);
    downloads++; remaining=package_size-truncate_by+trailing; return package;
}
#define esp_http_client_open(c,n) 0
#define esp_http_client_fetch_headers(c) (chunked?0:(int64_t)remaining)
#define esp_http_client_get_status_code(c) http_code
#define esp_http_client_is_chunked_response(c) chunked
#define esp_http_client_cleanup(c) ((void)0)
#define esp_http_client_is_complete_data_received(c) (remaining==0)
static int esp_http_client_read(uint8_t *c,char *out,size_t n) {
    if (n>remaining) n=remaining;
    size_t fragment=c==feed?7:1031;
    if (n>fragment) n=fragment;
    memcpy(out,c+cursor,n); cursor+=n; remaining-=n;
    return (int)n;
}
#define httpd_req_recv(req,out,n) esp_http_client_read(package,out,n)
#include "ota_internal.h"
#include "production.inc"

static uint8_t *load(const char *path, size_t *n) {
    FILE *f=fopen(path,"rb"); assert(f); fseek(f,0,SEEK_END); *n=ftell(f); rewind(f);
    uint8_t *data=calloc(*n+1,1); assert(data && fread(data,1,*n,f)==*n); fclose(f);
    return data;
}
static void stable(void) {
    assert(!dsp && !paused && !quiet && !s_g90_update_held);
    assert(!selected && !rebooted);
}
static void check(void) {
    update_check_now(); assert(update_check_in_progress());
    assert(!g90_ota_download(banner,why,sizeof(why)));
    poll_once(); assert(update_check_available()); stable();
}
static void download(void) {
    assert(g90_ota_download(banner,why,sizeof(why)));
    assert(!g90_ota_download(banner,why,sizeof(why)) && !g90_ota_install(banner,why,sizeof(why)));
    poll_once(); stable();
}
static void failed(void) {
    assert(ota_update_get_state(NULL,why,sizeof(why))==OTA_FAILED && why[0]);
    assert(!g90_ota_install(banner,why,sizeof(why)));
    stable(); check();
}
static void test_versions(void) {
    char label[32], path[240];
    const char *ids[] = {"v2.5.1-G90.31", "v2.5.1-G90.30", "v2.4.0-G90.32",
        "v2.5.2-G90.1", "v2.6.0-G90.1", "v3.0.0-G90.1", "v2.5.1-G90.031",
        "v2.5.1-G90-r31", "v2.5.1-KX3-r1", "v99999.99999.99999-G90.99999", NULL};
    const char *labels[] = {"v2.5.1-G90-r31", "v2.5.1-G90.30", "v2.4.0-G90.32",
        "v2.5.2-G90-r1", "v2.6.0-G90-r1", "v3.0.0-G90-r1", "v2.5.1-G90.031",
        "v2.5.1-G90-r31", "v2.5.1-KX3-r1", "v99999.99999.99999-G90-r99999", ""};
    for (size_t i=0; i<sizeof(ids)/sizeof(*ids); ++i) {
        g90_release_label(ids[i],label,sizeof label);
        assert(!strcmp(label,labels[i]));
    }
    assert(g90_release_url(ids[0],path,sizeof path));
    assert(strstr(path,"refs/tags/v2.5.1-G90.31/firmware/Tab5/v2.5.1-G90.31/v2.5.1-G90.31.g90"));
    assert(!g90_release_url(labels[0],path,sizeof path));
    assert(g90_version_allowed(ids[0],ids[1],false));
    assert(!g90_version_allowed(ids[1],ids[0],false));
    assert(!g90_version_allowed(labels[0],ids[1],false));
    assert(g90_version_allowed(ids[3],ids[0],false));
    puts("PASS  public release labels, historical names and OTA-only IDs");
    g90_release_t out; bool newer;
    char body[512],url[192];
    const char *bad[]={"v2.4.0-dev.21","v2.4.0-r0","v2.4.0-r01","v02.4.0","2.4.0","v2.4.0/../","v2.4.0-r","v2.4.0+git","v2.4.10000"};
    for (unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++) assert(!g90_release_url(bad[i],url,sizeof(url)));
    assert(!g90_release_url("v2.5.1-G90.30/extra",url,sizeof(url)));
    assert(!g90_release_url("v2.5.1-G90.028",url,sizeof(url)));
    assert(!g90_release_url("v2.5.1-G90.0",url,sizeof(url)));
    assert(g90_release_url("v2.5.0-G90.1",url,sizeof(url)) && !g90_release_url("v2.5.0-G90.1",url,8));
    snprintf(body,sizeof(body),"{\"target\":\"%s\",\"version\":\"v2.4.0-G90.10\",\"size\":80000,\"sha256\":\"%064d\"}",G90_OTA_TARGET,0);
    assert(g90_release_parse(body,strlen(body),"v2.4.0-G90.9",&out,&newer) && newer);
    assert(g90_release_parse(body,strlen(body),"v2.4.0-G90.1",&out,&newer) && newer);
    assert(g90_release_parse(body,strlen(body),"v2.4.0-G90.10",&out,&newer) && !newer);
    assert(g90_release_parse(body,strlen(body),"v2.5.0-G90.1",&out,&newer) && !newer);
    assert(!g90_release_parse(body,strlen(body),"v2.4.0-dev.1",&out,&newer));
    assert(!g90_release_parse(body,strlen(body)-1,"v2.4.0-G90.1",&out,&newer));
    assert(!g90_release_parse(body,513,"v2.4.0-G90.1",&out,&newer));
    char *sha=strstr(body,"0000000000"); *sha='x';
    assert(!g90_release_parse(body,strlen(body),"v2.4.0-G90.1",&out,&newer)); *sha='0';
    size_t end=strlen(body)-1;
    strcpy(body+end,",\"size\":80000}");
    assert(!g90_release_parse(body,strlen(body),"v2.4.0-G90.1",&out,&newer));
    strcpy(body+end,",\"url\":\"https://example.com\"}");
    assert(!g90_release_parse(body,strlen(body),"v2.4.0-G90.1",&out,&newer));
}

int main(int argc, char **argv) {
    assert(argc==4);
    active=atoi(argv[3]); assert(active==0 || active==1);
    feed=load(argv[1],&feed_size); package=load(argv[2],&package_size);
    memcpy(authenticated,package,sizeof(authenticated));
    ota_update_mark_valid();
    const char *version=(const char *)package+OTA_ENVELOPE+48;
    // Include the actual shipping updater on the G90-r31 transition.
    const char *previous = !strcmp(version,"v2.5.1-G90.29") ? "v2.5.1-G90.28" :
                           !strcmp(version,"v2.5.1-G90.30") ? "v2.5.1-G90.29" : "v2.5.1-G90.30";
    printf("Replay %s -> %s\n", previous, version);
    app_desc.version=previous;
    snprintf(tag_url,sizeof(tag_url),"https://raw.githubusercontent.com/RadHiveFun/g90-tab5-panadapter/refs/tags/%s/firmware/Tab5/%s/%s.g90",version,version,version);
    test_versions();
    assert(!strcmp(G90_OTA_TARGET,"radhive-g90-tab5-v1"));
    update_check_start(); poll_once();
    assert(!rx_checks && !downloads && !g90_ota_install(banner,why,sizeof(why)));
    online=true; poll_once(); now=CHECK_DELAY_US-1; poll_once(); assert(!rx_checks);
    now++; overlay=true; poll_once(); overlay=false;
    qso=true; poll_once(); qso=false; quiet=true; poll_once(); quiet=false;
    ft8=1; poll_once(); ft8=0; wspr=true; poll_once(); wspr=false;
    voice=0; poll_once(); voice=-1; sstv=true; poll_once(); sstv=false;
    s_g90_transmitting=true; poll_once(); s_g90_transmitting=false;
    assert(!rx_checks);
    http_code=302; poll_once(); assert(rx_checks==1 && g90_ota_check_error());
    now+=RETRY_US-1; poll_once(); assert(rx_checks==1);
    http_code=200; now++; poll_once(); assert(rx_checks==2 && !strcmp(version,banner));
    now+=CHECK_PERIOD_US-1; poll_once(); assert(rx_checks==2);
    now++; poll_once(); assert(rx_checks==3 && !downloads && !begun);
    online=false; poll_once(); assert(!g90_ota_download(banner,why,sizeof(why)));
    online=true; poll_once(); now+=CHECK_DELAY_US; poll_once(); assert(rx_checks==4);
    app_desc.version=version; update_check_now(); poll_once(); assert(!update_check_available() && !banner[0]);
    app_desc.version=previous; char *product=strstr((char *)feed,G90_OTA_TARGET); assert(product);
    product[0]^=1; update_check_now(); poll_once(); assert(!update_check_available() && g90_ota_check_error());
    product[0]^=1; check();
    assert(!g90_ota_download("v9.9.9",why,sizeof(why)));
    ft8=1; assert(!g90_ota_download(banner,why,sizeof(why))); ft8=0;
    assert(g90_ota_download(banner,why,sizeof(why)));
    sstv=true; poll_once(); sstv=false; failed(); assert(!downloads);
    http_code=301; download(); http_code=200; failed();
    truncate_by=1; download(); truncate_by=0; failed();
    uint32_t size=slots[1-active].size; slots[1-active].size=1024;
    download(); slots[1-active].size=size; failed();
    // Header, length, signature, chip, IDF metadata, product and version.
    size_t offsets[]={0,8,45,128,128+12,128+23,128+32,128+48,128+80,128+190};
    for(size_t i=0;i<sizeof(offsets)/sizeof(*offsets);i++){
        package[offsets[i]]^=1; download(); package[offsets[i]]^=1; failed();
    }
    char saved_version[32], saved_url[sizeof tag_url];
    strcpy(saved_version,banner); strcpy(saved_url,tag_url);
    strcpy(offer.version,"v2.5.1-G90.999");
    strcpy(banner,offer.version);
    assert(g90_release_url(banner,tag_url,sizeof tag_url));
    download(); // The package is correctly signed but has a different version.
    strcpy(tag_url,saved_url);
    failed(); assert(!strcmp(banner,saved_version));
    assert(!begun);
    offer.sha256[0]^=1; download(); failed();
    assert(aborted==1);
    chunked=true; trailing=1; download(); trailing=0; failed();
    assert(aborted==2);
    chunked=true; truncate_by=7; download(); truncate_by=0; failed();
    package[package_size-100]^=1; download(); package[package_size-100]^=1; failed();
    package[0x2000]^=1; download(); package[0x2000]^=1; failed();
    fail_flash=true; download(); fail_flash=false; failed();
    inject_tx=true; download(); inject_tx=false; s_g90_transmitting=false; failed();
    fail_dsp=true; download(); fail_dsp=false; failed();
    assert(aborted==8 && !verified);
    fail_verify=true; download(); fail_verify=false; failed();
    assert(verified==1);
    download(); assert(ota_update_reboot_pending());
    int pct=0; assert(ota_update_get_state(&pct,NULL,0)==OTA_DONE && pct==100);
    assert(ota_update_from_github() && !ota_update_restart_allowed());
    assert(!g90_ota_install("v2.5.1-G90.17",why,sizeof(why)));
    httpd_req_t req={package_size};
    assert(ota_update_upload(&req)==409);
    int before=rx_checks;
    update_check_now(); now+=CHECK_PERIOD_US; poll_once();
    assert(before==rx_checks && !g90_ota_download(banner,why,sizeof(why)));
    qso=true; assert(!g90_ota_install(banner,why,sizeof(why))); qso=false;
    assert(g90_ota_install(banner,why,sizeof(why))); ft8=1; poll_once(); ft8=0;
    failed(); assert(!selected);
    download(); assert(g90_ota_install(banner,why,sizeof(why))); fail_boot=true;
    poll_once(); fail_boot=false; failed();
    chunked=false; download(); assert(ota_update_reboot_pending());
    assert(!selected && !rebooted && verified==4);
    // Confirmations need a fresh physical press, even across a dialog refresh.
    s_open=true; s_action=ACT_CHECK; strcpy(shown_version,banner);
    lv_event_t press=LV_EVENT_PRESSED, click=LV_EVENT_CLICKED;
    ok_btn_cb(&press); s_action=ACT_RESTART; ok_btn_cb(&click);
    assert(!g90_ota_installing());
    ok_btn_cb(&press); shown_version[1]^=1; ok_btn_cb(&click);
    assert(!g90_ota_installing()); strcpy(shown_version,banner);
    ok_btn_cb(&click); assert(!g90_ota_installing());
    vt_finger_t finger={1,1,2,2}; int32_t x[2],y[2];
    assert(virtual_touch_start(&finger,1,2000)); virtual_touch_set_local_only(true);
    assert(!virtual_touch_sample(x,y) && !virtual_touch_start(&finger,1,100));
    now+=200000; assert(virtual_touch_sample(x,y)==-1 && !virtual_touch_start(&finger,1,100));
    virtual_touch_set_local_only(false); assert(virtual_touch_start(&finger,1,100));
    online=false; ok_btn_cb(&press); ok_btn_cb(&click);
    assert(g90_ota_installing() && !g90_ota_install(banner,why,sizeof(why))); poll_once();
    assert(selected==1 && rebooted==1 && written==package_size-OTA_ENVELOPE);
    ota_update_mark_valid(); assert(!marked);
    boot_state=ESP_OTA_IMG_PENDING_VERIFY; ota_update_mark_valid(); assert(marked==1);
    printf("OTA %d -> %d: %zu application bytes, %u failures contained, one confirmed boot selection\n",
           active,1-active,written,ota_update_get_fail_seq());
    // Simulate a separate boot for a local upload of the same fixture.
    state=OTA_IDLE; selected=rebooted=0; cursor=0; remaining=package_size;
    assert(ota_claim_local() && ota_update_upload(&req)==409);
    ota_release_job();
    assert(ota_update_upload(&req)==200 && selected==1 && !rebooted);
    assert(ota_update_restart_allowed() && !ota_update_from_github() && s_g90_update_held);
    assert(!g90_ota_install(banner,why,sizeof(why)));
    audio_tx_release_update();
    puts("PASS  signed LAN upload selected the inactive slot and kept the restart separate");
    free(feed);free(package);
    return 0;
}
