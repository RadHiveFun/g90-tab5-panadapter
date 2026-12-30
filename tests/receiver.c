// Drive the actual receiver task's connect, stream, callbacks and teardown.
// Only the IDF API boundary is substituted. No real USB access.
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "fixture.h"
#include "link.h"

typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_TIMEOUT, ESP_ERR_NO_MEM, ESP_ERR_NOT_SUPPORTED, pdTRUE = 1, pdPASS = 1 };
#define ESP_ERROR_CHECK(x) assert((x) == ESP_OK)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(x) ESP_ERROR_CHECK(x)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOG_BUFFER_HEX_LEVEL(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define EXT_RAM_BSS_ATTR
#define CONFIG_G90_VID 0xcafe
#define CONFIG_G90_PID 0x4011
#define pdMS_TO_TICKS(x) (x)
#define xTaskCreatePinnedToCore(...) pdPASS
static int64_t ms;
static int64_t esp_timer_get_time(void) { return ms*1000; }
static void vTaskDelay(unsigned n) { ms += n; }
void usb_patch_counters_report(void) {}

typedef struct { unsigned size, used, capacity; uint8_t buf[16][8192]; } mock_queue_t;
typedef mock_queue_t *QueueHandle_t;
static QueueHandle_t xQueueCreate(int n, int size)
{
    static mock_queue_t q[4];
    static int next;
    assert(n > 0 && n <= 16 && size <= 8192 && next < 4);
    q[next].size = size;
    q[next].capacity = n;
    return &q[next++];
}
static void xQueueReset(QueueHandle_t q) { q->used = 0; }
static void xQueueOverwrite(QueueHandle_t q, const void *v) { memcpy(q->buf, v, q->size); q->used = 1; }
static int xQueueSend(QueueHandle_t q, const void *v, int ticks)
{
    if (q->used == q->capacity) return 0;
    memcpy(q->buf[q->used++], v, q->size);
    return 1;
}
static int xQueuePeek(QueueHandle_t q, void *v, int t)
{
    if (!q->used) return 0;
    memcpy(v, q->buf, q->size);
    return 1;
}
static int xQueueReceive(QueueHandle_t q, void *v, int t)
{
    if (!xQueuePeek(q, v, t)) return 0;
    memmove(q->buf, q->buf+1, --q->used * sizeof(q->buf[0]));
    return 1;
}

typedef unsigned usb_host_client_handle_t;
typedef void *usb_device_handle_t;
typedef struct { unsigned idVendor, idProduct; } usb_device_desc_t;
typedef struct { unsigned bNumInterfaces, wTotalLength; } usb_config_desc_t;
typedef struct { unsigned bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, bNumEndpoints; } usb_intf_desc_t;
typedef struct { unsigned bEndpointAddress, bmAttributes; } usb_ep_desc_t;
enum { USB_HOST_CLIENT_EVENT_NEW_DEV, USB_HOST_CLIENT_EVENT_DEV_GONE };
typedef struct {
    int event;
    struct { uint8_t address; } new_dev;
    struct { usb_device_handle_t dev_hdl; } dev_gone;
} usb_host_client_event_msg_t;
typedef struct {
    int is_synchronous, max_num_event_msg;
    struct { void (*client_event_callback)(const usb_host_client_event_msg_t *, void*); } async;
} usb_host_client_config_t;
#define usb_host_client_register(cfg, out) ESP_OK
#define usb_host_device_addr_list_fill(...) ESP_OK
#define usb_host_client_handle_events(...) ((void)0)
#define usb_host_client_unblock(...) ((void)0)
#define usb_host_device_close(...) ((void)0)
static int usb_host_device_open(unsigned c, uint8_t a, usb_device_handle_t *d) { *d = (void *)(uintptr_t)a; return 0; }
static int usb_host_get_device_descriptor(usb_device_handle_t d, const usb_device_desc_t **p)
{
    static const usb_device_desc_t ids[] = {{0xcafe,0x4011},{0x303a,0x4010}};
    *p = &ids[(uintptr_t)d == 9];
    return 0;
}
static int usb_host_get_active_config_descriptor(usb_device_handle_t d, const usb_config_desc_t **p)
{
    static const usb_config_desc_t cfg = {5,250};
    *p = &cfg;
    return 0;
}
static const usb_intf_desc_t *usb_parse_interface_descriptor(const usb_config_desc_t *cfg, int i, int alt, int *off)
{
    static const usb_intf_desc_t ifaces[] = {{1,1,32,0},{1,2,32,0},{1,2,32,0},{2,2,0,1},{10,0,0,2},{1,2,32,1}};
    return &ifaces[alt ? 5 : i];
}
static const usb_ep_desc_t *usb_parse_endpoint_descriptor_by_index(const usb_intf_desc_t *d, int i, int len, int *off)
{
    static const usb_ep_desc_t ep = {0x81,1};
    return &ep;
}

typedef void *cdc_acm_dev_hdl_t, *uac_host_device_handle_t;
typedef int uac_host_device_event_t, uac_host_driver_event_t;
#define CDC_HOST_SUSPEND_RESUME_API_SUPPORTED
enum { CDC_ACM_HOST_ERROR, CDC_ACM_HOST_DEVICE_DISCONNECTED, CDC_ACM_HOST_DEVICE_SUSPENDED,
       CDC_ACM_HOST_DEVICE_RESUMED, UAC_HOST_DRIVER_EVENT_DISCONNECTED,
       UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR, UAC_HOST_DRIVER_EVENT_RX_CONNECTED, UAC_STREAM_RX };
typedef struct { int type; } cdc_acm_host_dev_event_data_t;
typedef struct { int driver_task_stack_size, driver_task_priority, xCoreID; } cdc_acm_host_driver_config_t;
typedef struct {
    unsigned vid, pid, dev_addr, interface_idx, connection_timeout_ms, in_buffer_size, out_buffer_size;
    void (*event_cb)(const cdc_acm_host_dev_event_data_t*, void*);
    bool (*data_cb)(const uint8_t*,size_t,void*);
    void *user_arg;
} cdc_acm_host_open_config_t;
typedef struct { int dwDTERate, bCharFormat, bParityType, bDataBits; } cdc_acm_line_coding_t;
typedef struct {
    int create_background_task, task_priority, stack_size, core_id;
    void (*callback)(uint8_t, uint8_t, int, void*);
} uac_host_driver_config_t;
typedef struct {
    int addr, iface_num, buffer_size;
    void (*callback)(void*, int, void*);
    void *callback_arg;
} uac_host_device_config_t;
typedef struct { unsigned addr, type, iface_num, iface_alt_num, VID, PID; } uac_host_dev_info_t;
typedef struct { unsigned format, channels, bit_resolution, sample_freq[1]; } uac_host_dev_alt_param_t;
typedef struct { unsigned channels, bit_resolution, sample_freq; } uac_host_stream_config_t;

#define cdc_acm_host_install(cfg) ESP_OK
#define uac_host_install(cfg) ESP_OK
static cdc_acm_host_open_config_t opened;
static g90_status_t s;
static unsigned reads, transmitted, selections, releases, blocks, opens;
static bool no_cat, wrong_id, stall, duplicate, drop, suspend, reject_source;
static unsigned batches, ptt_on, stopped;
static int cdc_acm_host_open(const cdc_acm_host_open_config_t *cfg, void **out)
{
    assert(cfg->dev_addr == 7 && cfg->interface_idx == 3 && cfg->vid == 0xcafe && cfg->pid == 0x4011);
    opened = *cfg;
    *out = &opened;
    ++opens;
    return 0;
}
static int cdc_acm_host_set_control_line_state(void *dev, bool dtr, bool rts)
{
    assert(!dtr && !rts);
    releases++;
    return 0;
}
static int cdc_acm_host_line_coding_set(void *dev, const cdc_acm_line_coding_t *lc)
{
    assert(lc->dwDTERate == 19200 && lc->bDataBits == 8 && !lc->bCharFormat && !lc->bParityType);
    return 0;
}
static int cdc_acm_host_send_custom_request(void *dev, int type, int op, int val, int idx, int len, void *dst)
{
    if (type == 0x01) {
        assert(!wrong_id && op == 0x0b && !val && idx == 2 && !len && (s.flags & G90_CAPTURE));
        stopped++;
        s.flags &= ~G90_CAPTURE;
        s.generation++;
        return ESP_ERR_TIMEOUT; // lost SET_INTERFACE ACK
    }
    assert(idx == G90_INDEX);
    if (op == G90_SET_SOURCE) {
        assert(type == 0x40 && !len && val <= 1 && !(s.flags & G90_CAPTURE));
        selections++;
        if (reject_source) return ESP_ERR_TIMEOUT;
        s.active = s.requested = val;
        s.generation++;
        return 0;
    }
    assert(type == 0xc0 && len == 32);
    memset(dst, 0, 32);
    if (op == G90_FIRMWARE) strcpy(dst, wrong_id ? "other" : product);
    else if (op == G90_STATUS) memcpy(dst, &s, 32);
    else {
        assert(op == G90_STATS && val <= 3);
        if (val == G90_KEYS_PAGE) ((g90_key_stats_t *)dst)->ptt_on = ptt_on;
    }
    return 0;
}
#ifdef CONFIG_G90_RADIO_CONTROL
static unsigned setters;
static bool up100, lsb;
#endif
static int cdc_acm_host_data_tx_blocking(void *dev, const uint8_t *b, size_t n, int timeout)
{
    assert((s.flags & G90_CAPTURE) && !wrong_id && n >= 6 && n <= 11);
    assert(!memcmp(b,freq_tx,4) && b[n-1]==0xfd);
    transmitted++;
    if (no_cat && reads > 25) return 0;
    uint8_t rx[32] = {0xfe,0xfe,0xe0,0x70,b[4],b[5],0,0,0};
    size_t size;
    if (b[4] == 3 || b[4] == 4) {
        assert(n == 6);
        size = b[4] == 3 ? sizeof(freq_rx) : sizeof(mode_rx);
        memcpy(rx,b[4] == 3 ? freq_rx : mode_rx,size);
#ifdef CONFIG_G90_RADIO_CONTROL
        if (b[4] == 3 && up100) rx[12] = 0x41;
        if (b[4] == 4 && lsb) rx[11] = 0;
#endif
    } else {
#ifdef CONFIG_G90_RADIO_CONTROL
        if (b[4]==0x26 && n==7) {
            assert(b[5]==0);
            rx[6]=!lsb;
            rx[7]=0;
            rx[8]=2;
            size=10;
        } else if (b[4]==0x1a) {
            assert(n==7 && b[5]==3);
            rx[6]=0x28;
            size=8;
        } else if (b[4]==5 || b[4]==0x26) {
            assert(batches==7500 && setters < 4);
            assert(b[4] == ((setters%2) ? 0x26 : 5));
            if (b[4]==5) {
                assert(n==11 && !b[5] && b[6]==(setters ? 0x40 : 0x41) &&
                       b[7]==7 && b[8]==0x14 && !b[9]);
                up100 = !setters;
            } else {
                assert(n==10 && b[5]==0 && b[6]==(setters==3) && b[7]==0 && b[8]==2);
                lsb = b[6]==0;
            }
            setters++;
            rx[4]=0xfb;
            size=6;
        } else if (b[4]==0x11) {
            assert(n==6);
            rx[5]=0;
            size=7;
        } else {
            assert(n==7);
            size=8;
            if (b[4]==0x14 || b[4]==0x15) {
                size=9;
                rx[6]=1;
                rx[7]=0x20;
            } else if (b[4]==0x21) {
#ifdef CONFIG_G90_CAT_RIT
                assert(b[5]==0);
                size=10;
#else
                assert(false && "echo-only RIT query on the bench G90S");
#endif
            }
            else assert(b[4]==0x16 || (b[4]==0x1c && b[5]==0));
        }
        rx[size-1]=0xfd;
        memmove(rx+n,rx,size);
        memcpy(rx,b,n);
        size+=n;
#else
        assert(false);
#endif
    }
    opened.data_cb(rx, 4, opened.user_arg);
    opened.data_cb(rx+4, size-4, opened.user_arg);
    return 0;
}
static int cdc_acm_host_close(void *dev) { assert(!(s.flags & G90_CAPTURE)); return 0; }

static int uac_host_device_open(const uac_host_device_config_t *cfg, void **out)
{
    assert(cfg->addr == 7 && cfg->iface_num == 2 && cfg->callback_arg == opened.user_arg);
#ifdef CONFIG_G90_ACC_CHECK
    assert(s.active == G90_ACC && !selections);
#else
    assert(s.active == G90_IQ && selections);
#endif
    assert(s.state == G90_READY && s.flags == G90_MUTED && !wrong_id);
    *out = &s;
    return 0;
}
static int uac_host_get_device_info(void *dev, uac_host_dev_info_t *info)
{
    *info = (uac_host_dev_info_t){7,UAC_STREAM_RX,2,1,0xcafe,0x4011};
    return 0;
}
static int uac_host_get_device_alt_param(void *dev, int alt, uac_host_dev_alt_param_t *p)
{
    *p = (uac_host_dev_alt_param_t){1,2,16,{48000}};
    return 0;
}
static int uac_host_device_start(void *dev, const uac_host_stream_config_t *cfg)
{
    assert(cfg->channels == 2 && cfg->bit_resolution == 16 && cfg->sample_freq == 48000);
    s.flags |= G90_CAPTURE;
    s.generation++;
    return 0;
}
static int uac_host_device_close(void *dev) { s.flags &= ~G90_CAPTURE; s.generation++; return 0; }
static int uac_host_device_read(void *dev, uint8_t *raw, size_t cap, uint32_t *n, int timeout);
bool cat_poll_is_paused(void) { return false; }
#include "../main/usb/receiver.c"

typedef void *RingbufHandle_t;
#define ESP_ERR_NOT_SUPPORTED 3
#define xRingbufferCreateWithCaps(...) ((void*)1)
static unsigned held_bytes, floor_resets;
static bool ring_full;
void ui_flat_mode_reset(void) { floor_resets++; }
static void *xRingbufferReceive(RingbufHandle_t r, size_t *bytes, int wait)
{
    if (held_bytes == 8) { held_bytes = 4; return NULL; }
    assert(held_bytes == 4);
    *bytes = held_bytes;
    held_bytes = 0;
    return r;
}
#define xRingbufferReceiveUpTo(...) NULL
#define vRingbufferReturnItem(...) ((void)0)
#define xRingbufferGetCurFreeSize(...) (SAMPLE_RING_BYTES - held_bytes)
static int xRingbufferSend(RingbufHandle_t r, const void *buf, size_t bytes, int wait)
{
    assert(s.active == G90_IQ && bytes == 7680 && r && !wait);
    const int16_t *v = buf;
    assert(v[0] == -1234 && v[1] == INT16_MAX && v[2] == 123 && v[3] == -200);
    return !ring_full;
}
void iq_balance_reset(void) {}
void iq_balance_apply(int16_t *i, int16_t *q) {}
void dsp_rxaudio_forward(const int16_t *pairs, size_t n_pairs)
{
    assert(s.active == G90_IQ && n_pairs == 1920);
    static uint32_t previous;
    if (previous != audio_g90_epoch()) blocks = 0;
    previous = audio_g90_epoch();
    blocks++;
}
#include "../main/audio/audio.c"

static int uac_host_device_read(void *dev, uint8_t *raw, size_t cap, uint32_t *n, int timeout)
{
    ms += 40;
    if (stall) return ESP_ERR_TIMEOUT;
    assert(++reads <= batches+1 && cap >= 7680);
    *n = 7680;
    memset(raw, 0, *n);
#ifndef CONFIG_G90_ACC_CHECK
    int16_t probe[] = {-1234, INT16_MIN, 123, 200};
    memcpy(raw, probe, sizeof(probe));
    // Simulate FT4's idle recovery while I/Q and CAT are both live.
    static uint32_t epoch, connection, seq;
    if (batches == 7500 && reads == 6000) {
        epoch = audio_g90_epoch();
        connection = atomic_load(&token);
        seq = frame.sequence;
        assert(audio_dial_for_last_read() == 14074000 && !floor_resets);
        iq_balance_reset();
        audio_request_reset();
        audio_request_reset();
        assert(!audio_g90_push(raw, 0, epoch));
        assert(!audio_g90_push(raw, 3, epoch));
        assert(!audio_g90_push(raw, *n, epoch + 1));
        assert(!floor_resets);
    }
    if (batches == 7500 && reads == 6001) {
        assert(floor_resets == 1 && frame.sequence == seq + 1);
        assert(audio_g90_epoch() == epoch && atomic_load(&token) == connection);
        assert(audio_dial_for_last_read() == 14074000 && !audio_get_dropped_total());
        assert(!cat.timeouts && !cat.rejects);
    }
#endif
#ifdef CONFIG_G90_RADIO_CONTROL
    if (batches==7500 && (reads==25 || reads==55)) {
        const uint32_t connection = atomic_load(&token);
        if (reads==55) assert(frame.dial.hz==14074100 && frame.dial.mode==0);
        assert(!receiver_tune(connection+1,CIV_MODE,1));
        assert(receiver_tune(connection,CIV_FREQ,reads==25 ? 14074100 : 14074000));
        assert(receiver_tune(connection,CIV_MODE,reads==25 ? 0 : 1));
        assert(!receiver_tune(connection,CIV_MODE,1)); // the pending pair fills the queue
    }
#endif
    if (reads > batches) {
        // No sample from this batch may reach even a partial FFT or FT8 slot.
        memset(raw, 0x77, *n);
        if (duplicate) discover(8);
        else if (drop) audio_event(dev, UAC_HOST_DRIVER_EVENT_DISCONNECTED, opened.user_arg);
        else if (suspend) {
            cdc_acm_host_dev_event_data_t event = {.type = CDC_ACM_HOST_DEVICE_SUSPENDED};
            opened.event_cb(&event, opened.user_arg);
        }
        else { s.active = s.requested = G90_ACC; s.session++; }
    }
    return 0;
}

static void gone(int addr)
{
    usb_host_client_event_msg_t event = {.event = USB_HOST_CLIENT_EVENT_DEV_GONE, .dev_gone.dev_hdl = (void *)(uintptr_t)addr};
    physical_event(&event, NULL);
}

int main(void)
{
    assert(audio_init() == ESP_OK && !audio_tx_ready() && !audio_tx_claim_playback());
    assert(!audio_tx_test_start() && !audio_tx_keyed_test_start());
    assert(audio_tx_write_frames(NULL, 0, 0) == ESP_ERR_NOT_SUPPORTED);
    held_bytes = 8; // FFT owns one pair, one more is queued at reset
    audio_g90_reset(99);
    assert(!held_bytes && audio_g90_epoch() == 99);
    assert(receiver_start() == ESP_OK);
    discover(9);
    assert(count == 0);
    memcpy(&s, status_reply, sizeof(s));
    audio_arrival(7, 2, UAC_HOST_DRIVER_EVENT_RX_CONNECTED, NULL);
    discover(7);
    discover(8);
    assert(!g90_unique(devices,count,&bound));
    gone(8);
    assert(g90_unique(devices,count,&bound));
    wrong_id = true;
    disconnect_device(connect_device());
    assert(!transmitted && !selections && !releases);
    wrong_id = false;
    for (int pass = 0; pass < 5; pass++) {
        batches = pass ? 250 : 7500; // five minutes at simulated USB cadence
        duplicate = pass == 1;
        drop = pass == 2;
        no_cat = pass == 3;
        suspend = pass == 4;
        void *old = opened.user_arg;
        reads = transmitted = blocks = 0;
        const char *reason = connect_device();
        assert(frame.rate == 48000);
        assert(reads == batches+1 && transmitted && opens == releases+1);
#ifdef CONFIG_G90_ACC_CHECK
        assert(!frame.sequence && !blocks && !selections);
#else
        assert(blocks && blocks == frame.sequence);
        // The first frequency reply changes epoch and discards the first 40 ms.
#ifdef CONFIG_G90_RADIO_CONTROL
        if (!pass) {
            assert(setters==4 && frame.tuning==TUNE_OK && blocks > 7400);
            assert(cat.timeouts == 0 && cat.rejects == 0 && cat.meter_replies > 0);
            for (unsigned i=CIV_SMETER; i<CIV_FIELDS; ++i) {
#ifndef CONFIG_G90_CAT_RIT
                if (i==CIV_RIT || i==CIV_RIT_ON) {
                    assert(!frame.dial.until[i]);
                    continue;
                }
#endif
                assert(frame.dial.until[i]>ms);
            }
            assert(frame.dial.value[CIV_SMETER]==120);
            puts("PASS  extended polls, queued frequency + mode and restoration across DSP resets");
        } else
#endif
        assert(blocks == batches-1);
#endif
        if (no_cat) assert(frame.dial.hz && ms > frame.dial.freq_until && ms > frame.dial.mode_until);
        else assert(frame.dial.hz == 14074000 && frame.dial.mode == 1);
        unsigned writes = transmitted;
        disconnect_device(reason);
        assert(!frame.sequence && !frame.dial.hz && transmitted == writes);
        if (duplicate) gone(8);
        invalidate(old);
        if (pass == 0) {
            gone(7);
            discover(7);
            audio_arrival(7, 2, UAC_HOST_DRIVER_EVENT_RX_CONNECTED, NULL);
            assert(!still_bound() && g90_unique(devices,count,&bound));
        }
    }
#ifndef CONFIG_G90_ACC_CHECK
    assert(floor_resets == 1 && !audio_get_dropped_total());
    ring_full = true;
    reads = 0;
    assert(!strcmp(connect_device(), "Capture overrun"));
    assert(audio_get_dropped_total() == 1920);
    disconnect_device("overrun");
    ring_full = false;
    puts("PASS  FT4 soft reset keeps I/Q, CAT, dial and epoch live, full ring still stops capture");
#endif
    // Adapter resumed the old alternate after suspend, before re-identification.
    assert(!stopped);
    s.flags |= G90_CAPTURE;
    s.active = s.requested = G90_ACC;
    s.session++;
    s.generation++;
    stall = true;
    assert(!strcmp(connect_device(), "Capture timeout"));
    assert(stopped == 1);
    disconnect_device("timeout");
    unsigned before = selections;
#ifndef CONFIG_G90_ACC_CHECK
    reject_source = true;
    assert(!strcmp(connect_device(), "I/Q selection failed"));
    disconnect_device("rejected");
    assert(!strcmp(connect_device(), "I/Q failed    /    Reconnect USB"));
    disconnect_device("exhausted");
    assert(selections == before + 3);
    reject_source = false;
    gone(7);
    discover(7);
    assert(g90_unique(devices,count,&bound));
    puts("PASS  I/Q receiver, three source attempts maximum per failed session");
#else
    assert(!before);
    puts("PASS  ACC diagnostics, zero I/Q selections, FFT blocks or decoder submissions");
#endif
    // Inject an adapter-side pulse counter increment even though both lines
    // are currently idle. There must be no new open while it is latched.
    ptt_on++;
    assert(!strcmp(connect_device(), "Check key counters"));
    disconnect_device("key change");
    unsigned count_before = opens;
    assert(!strcmp(connect_device(), "Key counter changed    /    Check USB"));
    assert(count_before == opens);
    puts("PASS  USB mock, 5 simulated min at 48000 pairs/s + CAT, wrong product, address reuse, duplicate, stale PCM, detach, suspend with resumed capture, J12 loss, stall");
    puts("PASS  injected key counter fault inhibits reopening, zero DTR/RTS assertions, playback, TX, KX3 or shutdown writes");
}
