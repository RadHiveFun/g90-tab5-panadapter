// Single owner for USB discovery, EP0, CI-V transactions and PCM lifetime.
// Driver callbacks enqueue bytes or invalidate a token, never touch the UI.
#include "receiver.h"
#include "util/usb_patch_counters.h"
#include "link.h"
#include "audio.h"
#include "cat.h"
#include <string.h>
#include <stdatomic.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include "usb/usb_helpers.h"
#include "usb/cdc_acm_host.h"
#include "usb/uac_host.h"

static const char *TAG = "g90";
static usb_host_client_handle_t observer;
static usb_device_handle_t held[128];
static g90_device_t devices[128], bound;
static unsigned count, lifetime;
static uintptr_t key_fault;
static cdc_acm_dev_hdl_t cdc;
static uac_host_device_handle_t uac;
static atomic_uint token, failed;
static g90_link_t link;
static QueueHandle_t frames, serial;
static EXT_RAM_BSS_ATTR rx_frame_t frame;
static atomic_bool stopping;
static civ_t cat;
typedef struct { uint32_t token; size_t size; uint8_t bytes[64]; } serial_chunk_t;
#ifdef CONFIG_G90_RADIO_CONTROL
typedef struct { uint32_t connection; int32_t value; uint8_t field; int64_t expires; } tuning_t;
static QueueHandle_t tuning;
static int64_t now_ms(void);

bool receiver_tune(uint32_t connection, uint8_t field, int32_t value)
{
    if (!tuning || connection != atomic_load(&token) || !civ_writable(field, value)) return false;
    tuning_t t = {.connection=connection, .value=value, .field=field, .expires=now_ms()+1200};
    return xQueueSend(tuning, &t, 0) == pdTRUE;
}
#endif

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }
static void sleep_ms(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

static void clear_frame(const char *state)
{
    uint32_t next = frame.epoch + 1;
    memset(&frame, 0, sizeof(frame));
    frame.epoch = next;
    frame.state = state;
    audio_g90_reset(frame.epoch);
    xQueueOverwrite(frames, &frame);
}

bool receiver_latest(rx_frame_t *out)
{
    return frames && xQueuePeek(frames, out, 0) == pdTRUE;
}

// Keep a reference to each matching physical USB device until DEV_GONE.
// Never pair independent cached class addresses across an unplug. The active
// configuration is authoritative even if one driver missed its arrival.
static void discover(uint8_t addr)
{
    if (!addr || addr >= 128 || held[addr]) return;
    usb_device_handle_t dev;
    const usb_device_desc_t *d;
    const usb_config_desc_t *cfg;
    if (usb_host_device_open(observer, addr, &dev) != ESP_OK) return;
    if (usb_host_get_device_descriptor(dev, &d) != ESP_OK ||
        !g90_match(d->idVendor, d->idProduct, CONFIG_G90_VID, CONFIG_G90_PID)) {
        usb_host_device_close(observer, dev);
        return;
    }
    held[addr] = dev;
    g90_device_t *item = &devices[count++];
    *item = (g90_device_t){.address = addr, .attachment = ++lifetime};
    if (usb_host_get_active_config_descriptor(dev, &cfg) != ESP_OK || cfg->bNumInterfaces != 5)
        return;
    int off;
    const usb_intf_desc_t *ac = usb_parse_interface_descriptor(cfg, 0, 0, &off);
    const usb_intf_desc_t *play = usb_parse_interface_descriptor(cfg, 1, 0, &off);
    const usb_intf_desc_t *ctl = usb_parse_interface_descriptor(cfg, G90_CDC_IF, 0, &off);
    const usb_intf_desc_t *data = usb_parse_interface_descriptor(cfg, 4, 0, &off);
    const usb_intf_desc_t *idle = usb_parse_interface_descriptor(cfg, G90_RX_IF, 0, &off);
    const usb_intf_desc_t *rx = usb_parse_interface_descriptor(cfg, G90_RX_IF, 1, &off);
    const usb_ep_desc_t *ep = rx && rx->bNumEndpoints == 1 ?
        usb_parse_endpoint_descriptor_by_index(rx, 0, cfg->wTotalLength, &off) : NULL;
    item->cdc = ctl && data && ctl->bInterfaceClass == 2 && ctl->bInterfaceSubClass == 2 &&
                data->bInterfaceClass == 10;
    item->capture = ac && play && idle && rx && ep && ac->bInterfaceClass == 1 &&
        ac->bInterfaceSubClass == 1 && ac->bInterfaceProtocol == 0x20 &&
        play->bInterfaceClass == 1 && play->bInterfaceSubClass == 2 &&
        !idle->bNumEndpoints && rx->bInterfaceClass == 1 && rx->bInterfaceSubClass == 2 &&
        rx->bInterfaceProtocol == 0x20 && (ep->bEndpointAddress & 0x80) &&
        (ep->bmAttributes & 3) == 1;
}

static void physical_event(const usb_host_client_event_msg_t *event, void *arg)
{
    if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        discover(event->new_dev.address);
    } else if (event->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        for (unsigned i = 0; i < count; i++) {
            uint8_t a = devices[i].address;
            if (held[a] != event->dev_gone.dev_hdl) continue;
            usb_host_device_close(observer, held[a]);
            held[a] = NULL;
            devices[i] = devices[--count];
            break;
        }
    }
}

static bool still_bound(void)
{
    usb_host_client_handle_events(observer, 0);
    g90_device_t one;
    return g90_unique(devices, count, &one) && one.attachment == bound.attachment;
}

static bool attached(void)
{
    return !atomic_load(&stopping) && still_bound() && atomic_load(&failed) != atomic_load(&token);
}

static void invalidate(void *arg)
{
    if ((uintptr_t)arg == atomic_load(&token)) atomic_store(&failed, (uintptr_t)arg);
}

static void cdc_event(const cdc_acm_host_dev_event_data_t *ev, void *arg)
{
    switch (ev->type) {
    case CDC_ACM_HOST_ERROR:
    case CDC_ACM_HOST_DEVICE_DISCONNECTED:
#ifdef CDC_HOST_SUSPEND_RESUME_API_SUPPORTED
    case CDC_ACM_HOST_DEVICE_SUSPENDED:
    case CDC_ACM_HOST_DEVICE_RESUMED:
#endif
        invalidate(arg);
        break;
    default: break;
    }
}

static bool cdc_bytes(const uint8_t *bytes, size_t length, void *arg)
{
    serial_chunk_t chunk = {.token = (uintptr_t)arg};
    while (length && chunk.token == atomic_load(&token)) {
        chunk.size = length > sizeof(chunk.bytes) ? sizeof(chunk.bytes) : length;
        memcpy(chunk.bytes, bytes, chunk.size);
        if (xQueueSend(serial, &chunk, 0) != pdTRUE) {
            invalidate(arg);
            break;
        }
        bytes += chunk.size;
        length -= chunk.size;
    }
    return true;
}

static void audio_event(uac_host_device_handle_t dev, uac_host_device_event_t event, void *arg)
{
    if (event == UAC_HOST_DRIVER_EVENT_DISCONNECTED || event == UAC_HOST_DEVICE_EVENT_TRANSFER_ERROR)
        invalidate(arg);
}

static void audio_arrival(uint8_t addr, uint8_t iface, uac_host_driver_event_t event, void *arg)
{
    // The observer's NEW_DEV queue owns discovery for both classes.
    if (event == UAC_HOST_DRIVER_EVENT_RX_CONNECTED && iface == G90_RX_IF)
        usb_host_client_unblock(observer);
}

static bool control(uint8_t type, uint8_t request, uint16_t value, uint16_t index,
                    uint16_t length, void *data)
{
    return cdc && cdc_acm_host_send_custom_request(cdc, type, request, value, index,
                                                   length, data) == ESP_OK;
}

static const g90_io_t io = {control, attached, now_ms, sleep_ms};

static bool confirm_source(bool streaming)
{
#ifdef CONFIG_G90_ACC_CHECK
    return g90_confirm_acc(&link, streaming);
#else
    return g90_confirm(&link, streaming);
#endif
}

static bool open_capture(void *arg)
{
    const uac_host_device_config_t config = {
        .addr = bound.address, .iface_num = G90_RX_IF, .buffer_size = 96 * 1024,
        .callback = audio_event, .callback_arg = arg,
    };
    if (!attached() || uac_host_device_open(&config, &uac) != ESP_OK) return false;
    uac_host_dev_info_t info;
    uac_host_dev_alt_param_t alt;
    if (uac_host_get_device_info(uac, &info) != ESP_OK || info.addr != bound.address ||
        info.type != UAC_STREAM_RX || info.iface_num != G90_RX_IF || info.iface_alt_num != 1 ||
        !g90_match(info.VID, info.PID, CONFIG_G90_VID, CONFIG_G90_PID) ||
        uac_host_get_device_alt_param(uac, 1, &alt) != ESP_OK || alt.format != 1 ||
        alt.channels != 2 || alt.bit_resolution != 16 || alt.sample_freq[0] != G90_SAMPLE_RATE)
        return false;
    const uac_host_stream_config_t stream = {
        .channels = 2, .bit_resolution = 16, .sample_freq = G90_SAMPLE_RATE,
    };
    // A new handle owns an empty ring and new transfers. Never race selection
    // against an already active alternate or reuse a pre-switch buffer.
    return confirm_source(false) && uac_host_device_start(uac, &stream) == ESP_OK &&
           confirm_source(true);
}

static bool key_counts(const char *stage, unsigned expected_ptt)
{
    if (!(link.capabilities & G90_CAP_STATS)) return true;
    g90_key_stats_t k;
    if (!g90_stats(&link, G90_KEYS_PAGE, &k)) return false;
    ESP_LOGI(TAG, "%s session=%lu gen=%lu lines=%lu PTT=%lu/%lu CW=%lu/%lu releases=%lu",
             stage, (unsigned long)link.session, (unsigned long)link.generation,
             (unsigned long)k.requests, (unsigned long)k.ptt_on, (unsigned long)k.ptt_off,
             (unsigned long)k.cw_on, (unsigned long)k.cw_off, (unsigned long)k.link_releases);
    static uint32_t ptt, cw;
    static bool seen;
    bool changed = seen && ((expected_ptt ? k.ptt_on - ptt != expected_ptt : k.ptt_on > ptt) ||
                            k.cw_on > cw);
    ptt = k.ptt_on;
    cw = k.cw_on;
    seen = true;
    if (changed) key_fault = bound.attachment;
    return !changed;
}

static bool check_keys(const char *stage) { return key_counts(stage, 0); }

#ifdef CONFIG_G90_TX
#include "g90_tx.inc"
#endif

static void report_dial(void)
{
    const int64_t now = now_ms();
    const bool freq = now < cat.dial.freq_until, mode = now < cat.dial.mode_until;
    ESP_LOGI(TAG, "CAT dial=%lu Hz mode=%s filter=%02x replies 03=%lu mode=%lu timeouts=%lu rejected=%lu sense=%u",
             (unsigned long)(freq ? cat.dial.hz : 0), mode ? civ_mode(cat.dial.mode) : "--",
             mode ? cat.dial.filter : 0, (unsigned long)cat.freq_replies,
             (unsigned long)cat.mode_replies, (unsigned long)cat.timeouts,
             (unsigned long)cat.rejects, link.ptt_sense);
}

#ifdef CONFIG_G90_RADIO_CONTROL
static long current_level(uint8_t field)
{
    return cat.dial.until[field] > now_ms() ? cat.dial.value[field] : -1;
}
#endif

static void diagnostics(void)
{
    report_dial();
#ifdef CONFIG_G90_RADIO_CONTROL
    ESP_LOGI(TAG, "CAT meter replies=%lu last=%04x raw=%ld AF=%ld RF_wire=%ld key=%ld "
             "NB_wire=%ld RF_valid=%u NB_level_valid=%u pitch=%ld mixed=%u",
             (unsigned long)cat.meter_replies, cat.meter_wire,
             current_level(CIV_SMETER), current_level(CIV_AF),
             current_level(CIV_RF), current_level(CIV_WPM), current_level(CIV_NBL),
             current_level(CIV_RF) >= 0 && !cat.dial.rf_unverified,
             current_level(CIV_NBL) >= 0 && !cat.dial.nb_unverified,
             current_level(CIV_PITCH), cat.mixed_levels);
#endif
#ifdef CONFIG_G90_RADIO_CONTROL
    ESP_LOGI(TAG, "CAT mode query=%s IF code=%ld", cat.dial.vfo_mode ? "26 00" : "04",
             current_level(CIV_IF_CODE));
#endif
    usb_patch_counters_report();
    g90_rx_stats_t r;
    g90_cat_stats_t c;
    g90_tx_stats_t t;
    if (g90_stats(&link, G90_RX_PAGE, &r) && g90_stats(&link, G90_CAT_PAGE, &c) &&
        g90_stats(&link, G90_TX_PAGE, &t))
        ESP_LOGI(TAG, "RX pairs=%lu bytes=%lu zero=%lu concealed=%lu drops=%lu short=%lu clips=%lu "
                 "CAT overflows=%lu full=%lu framing=%lu coding=%lu TX packets=%lu malformed=%lu "
                 "to_radio=%lu to_usb=%lu uart_short=%lu usb_short=%lu",
                 (unsigned long)r.pairs, (unsigned long)r.usb_bytes, (unsigned long)r.zero_packets,
                 (unsigned long)r.concealed_packets, (unsigned long)r.dropped_bytes,
                 (unsigned long)r.short_reads, (unsigned long)r.clips,
                 (unsigned long)c.fifo_overflows, (unsigned long)c.buffer_full,
                 (unsigned long)c.framing_errors, (unsigned long)c.coding_mismatches,
                 (unsigned long)t.usb_packets, (unsigned long)t.malformed_packets,
                 (unsigned long)c.to_radio, (unsigned long)c.to_usb,
                 (unsigned long)c.uart_short, (unsigned long)c.usb_short);
}

static bool poll_cat(void)
{
    if (cat_poll_is_paused()) {
        xQueueReset(serial);
#ifdef CONFIG_G90_RADIO_CONTROL
        xQueueReset(tuning);
        cat.writing = false;
        cat.setter = cat.verify = 0;
        cat.result = TUNE_IDLE;
#endif
        cat.used = cat.pending = 0;
        return true;
    }
    serial_chunk_t chunk;
    while (xQueueReceive(serial, &chunk, 0) == pdTRUE)
        if (chunk.token == atomic_load(&token))
            civ_feed(&cat, now_ms(), chunk.bytes, chunk.size);
    if (cat.dial.hz != frame.dial.hz || cat.dial.mode != frame.dial.mode ||
        (cat.dial.mode_until && !frame.dial.mode_until) || cat.dial.filter != frame.dial.filter)
        report_dial();
    if (cat.dial.hz != frame.dial.hz || (cat.dial.mode_until && frame.dial.mode_until &&
                                       cat.dial.mode != frame.dial.mode)) {
        clear_frame("Dial changed");
    }
    frame.dial = cat.dial;
    frame.ptt_sense = link.ptt_sense;
    audio_note_dial_hz(now_ms() < cat.dial.freq_until ? cat.dial.hz : 0);
#ifdef CONFIG_G90_RADIO_CONTROL
    frame.connection = atomic_load(&token);
    bool blocked = link.ptt_sense || (cat.dial.until[CIV_RXTX] > now_ms() &&
                                    cat.dial.value[CIV_RXTX]);
#ifdef CONFIG_G90_TX
    blocked |= tx_busy();
#endif
    if (blocked) {
        xQueueReset(tuning);
        if (cat.setter) { cat.setter = 0; cat.result = TUNE_FAILED; }
    }
    // Never dequeue a second user command while readback is outstanding.
    // A frequency change resets the FFT epoch, but not a queued mode for that dial.
    tuning_t t;
    if (!blocked && !cat.pending && cat.result != TUNE_WAIT &&
        xQueueReceive(tuning, &t, 0) == pdTRUE && t.connection == frame.connection) {
        if (now_ms() > t.expires || !civ_tune(&cat, now_ms(), t.field, t.value))
            cat.result = TUNE_FAILED;
    }
#endif
    uint8_t bytes[CIV_MAX];
    const int64_t now = now_ms();
    if (cat.pending && now >= cat.deadline)
        ESP_LOGW(TAG, "CAT timeout field=%u", cat.pending);
    size_t n = civ_next(&cat, now, bytes);
#ifdef CONFIG_G90_RADIO_CONTROL
    frame.tuning = cat.result;
    frame.mismatch = cat.mismatch;
    frame.returned = cat.returned;
#endif
    if (!n) return true;
    if (!link.streaming || !attached()) return false;
    if (!civ_packet_valid(&cat, bytes, n)) return false;
    return cdc_acm_host_data_tx_blocking(cdc, bytes, n, 100) == ESP_OK;
}

static const char *receive(void)
{
    static EXT_RAM_BSS_ATTR uint8_t raw[8192];
    int64_t last = now_ms(), start = last, report = last;
    uint64_t pairs = 0;
#ifdef CONFIG_G90_ACC_CHECK
    uint32_t differences = 0;
#endif
    xQueueReset(serial);
#ifdef CONFIG_G90_RADIO_CONTROL
    cat.extended = true;
#ifndef CONFIG_G90_CAT_RIT
    ESP_LOGI(TAG, "G90S CAT profile: RIT polling off");
#else
    ESP_LOGI(TAG, "G90S CAT profile: detecting RIT via 21 00");
#endif
    xQueueReset(tuning);
#endif
    for (;;) {
        uint32_t bytes = 0;
        esp_err_t err = uac_host_device_read(uac, raw, sizeof(raw), &bytes, pdMS_TO_TICKS(15));
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return "Capture stopped";
        if (!attached()) return "USB link lost";
        if (now_ms() - last > 500) return "Capture timeout";
        if (now_ms() - report >= 10000) {
            diagnostics();
            if (!check_keys("stream")) return "Check key counters";
            report = now_ms();
            ESP_LOGI(TAG, "host %llu pairs in %lld ms, %lu pairs/s", pairs, last-start,
                     (unsigned long)frame.rate);
#ifdef CONFIG_G90_ACC_CHECK
            ESP_LOGI(TAG, "ACC mismatched pairs=%lu", (unsigned long)differences);
#endif
        }
        // Confirm after reading, before parsing or publishing even a partial
        // block. An in-flight change invalidates this whole batch.
        if (!bytes) continue;
        if (!confirm_source(true) || now_ms() - last > 500) return "Source confirmation lost";
        last = now_ms();
        if (!poll_cat()) return "CAT transport error";
#ifdef CONFIG_G90_TX
        if (!tx_service()) return "Check G90 PTT and audio";
#endif
        pairs += bytes / 4;
        if (last - start >= 2000) frame.rate = pairs * 1000 / (last - start);
#ifdef CONFIG_G90_ACC_CHECK
        if (bytes % 4) return "Incomplete ACC frame";
        for (size_t pos = 0; pos < bytes; pos += 4)
            if (memcmp(raw + pos, raw + pos + 2, 2)) differences++;
        frame.time_ms = last;
        frame.state = differences ? "ACC channel mismatch" : "ACC diagnostic    /    Matched stereo";
        xQueueOverwrite(frames, &frame);
#else
        if (!audio_g90_push(raw, bytes, frame.epoch)) return "Capture overrun";
        if (!frame.sequence) frame.start_us = esp_timer_get_time();
        frame.sequence++;
        frame.time_ms = last;
        frame.state = "J2 I/Q";
        xQueueOverwrite(frames, &frame);
#endif
    }
}

bool receiver_active(void)
{
    rx_frame_t f;
    return receiver_latest(&f) && f.sequence && now_ms() - f.time_ms < 500;
}

void receiver_stop(void)
{
    atomic_store(&stopping, true);
}

static const char *connect_device(void)
{
    if (key_fault == bound.attachment) return "Key counter changed    /    Check USB";
    void *arg = (void *)(uintptr_t)(atomic_fetch_add(&token, 1) + 1);
    const cdc_acm_host_open_config_t cfg = {
        .vid = CONFIG_G90_VID, .pid = CONFIG_G90_PID, .dev_addr = bound.address,
        .interface_idx = G90_CDC_IF, .connection_timeout_ms = 150,
        .in_buffer_size = 64, .out_buffer_size = 64,
        .event_cb = cdc_event, .data_cb = cdc_bytes, .user_arg = arg,
    };
    if (cdc_acm_host_open(&cfg, &cdc) != ESP_OK) return "CDC open failed";
    static uintptr_t previous_attachment;
    static uint32_t previous_session;
    static bool exhausted;
    const uint32_t *previous = previous_attachment == bound.attachment ? &previous_session : NULL;
    if (!g90_identify(&link, &io, previous)) return "Check adapter / ACC";
    if (previous && *previous == link.session && exhausted) return "I/Q failed    /    Reconnect USB";
    previous_attachment = bound.attachment;
    previous_session = link.session;
    exhausted = false;
    if (!check_keys("CDC open")) return "Check key counters";
    const cdc_acm_line_coding_t lc = {
        .dwDTERate = G90_UART_BAUD, .bCharFormat = 0, .bParityType = 0, .bDataBits = 8,
    };
    if (cdc_acm_host_set_control_line_state(cdc, false, false) != ESP_OK ||
        cdc_acm_host_line_coding_set(cdc, &lc) != ESP_OK) return "CDC setup failed";
    if (!check_keys("lines released")) return "Check key counters";
#ifdef CONFIG_G90_ACC_CHECK
    clear_frame("Checking ACC");
#else
    clear_frame("Selecting J2 I/Q");
    if (!g90_select_iq(&link)) {
        exhausted = true;
        return "I/Q selection failed";
    }
#endif
    if (!open_capture(arg)) return "Capture start failed";
    if (!check_keys("capture ready")) return "Check key counters";
    return receive();
}

static void disconnect_device(const char *reason)
{
#ifdef CONFIG_G90_TX
    tx_disconnect();
#endif
    clear_frame(reason);
    ESP_LOGW(TAG, "%s", reason);
    if (uac) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(uac_host_device_close(uac));
        uac = NULL;
    }
    if (cdc) {
        if (attached()) g90_restore_acc(&link);
        ESP_ERROR_CHECK_WITHOUT_ABORT(cdc_acm_host_close(cdc));
        cdc = NULL;
    }
    link = (g90_link_t){0};
    cat = (civ_t){0};
    xQueueReset(serial);
}

static void usb_task(void *arg)
{
    uint8_t addresses[127];
    int n = 0;
    if (usb_host_device_addr_list_fill(sizeof(addresses), addresses, &n) == ESP_OK)
        for (int i = 0; i < n; i++) discover(addresses[i]);
    for (;;) {
        usb_host_client_handle_events(observer, 0);
        if (atomic_load(&stopping)) { sleep_ms(250); continue; }
        if (!g90_unique(devices, count, &bound)) {
            clear_frame(!count ? "Waiting for USB" : count > 1 ? "Multiple adapters" : "Wrong USB layout");
            usb_host_client_handle_events(observer, pdMS_TO_TICKS(500));
            continue;
        }
        clear_frame("Checking adapter");
        disconnect_device(connect_device());
        if (still_bound()) usb_host_client_handle_events(observer, pdMS_TO_TICKS(2000));
    }
}

esp_err_t receiver_start(void)
{
    frames = xQueueCreate(1, sizeof(rx_frame_t));
    serial = xQueueCreate(16, sizeof(serial_chunk_t));
    if (!frames || !serial) return ESP_ERR_NO_MEM;
#ifdef CONFIG_G90_RADIO_CONTROL
    // Page entry can submit a dial and a mode in the same UI callback.
    // poll_cat still writes one at a time and waits for each readback.
    tuning = xQueueCreate(2, sizeof(tuning_t));
    if (!tuning) return ESP_ERR_NO_MEM;
#endif
    const usb_host_client_config_t watch = {
        .is_synchronous = false, .max_num_event_msg = 16,
        .async.client_event_callback = physical_event,
    };
    ESP_ERROR_CHECK(usb_host_client_register(&watch, &observer));
    const cdc_acm_host_driver_config_t control_driver = {
        .driver_task_stack_size = 4096, .driver_task_priority = 7, .xCoreID = 0,
    };
    ESP_ERROR_CHECK(cdc_acm_host_install(&control_driver));
    const uac_host_driver_config_t audio_driver = {
        .create_background_task = true, .task_priority = 7, .stack_size = 5120,
        .core_id = 0, .callback = audio_arrival,
    };
    ESP_ERROR_CHECK(uac_host_install(&audio_driver));
    return xTaskCreatePinnedToCore(usb_task, "g90_usb", 8192, NULL, 5, NULL, 0) == pdPASS ?
           ESP_OK : ESP_ERR_NO_MEM;
}
