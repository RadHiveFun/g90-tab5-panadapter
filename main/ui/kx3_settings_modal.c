#include "kx3_settings_modal.h"

#include "audio.h"
#include "cat.h"
#include "feat/voice_tx.h"
#include "ft8_qso.h"
#include "ft8_robot.h"
#include "ft8_tx.h"
#include "rtty_tx.h"
#include "wspr_tx.h"
#include "kx3_port.h"
#include "receiver.h"
#include "settings.h"
#include "ui.h"
#include "ui_theme.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "lvgl.h"

static lv_obj_t *s_modal;
static lv_obj_t *s_cat_value;
static lv_obj_t *s_freq_value;
static lv_obj_t *s_mode_value;
static lv_obj_t *s_rit_value;
static lv_obj_t *s_af_value;
static lv_obj_t *s_rf_value;
static lv_obj_t *s_preamp_value;
static lv_obj_t *s_atten_value;
static lv_obj_t *s_agc_value;
static lv_obj_t *s_nb_value;
static lv_obj_t *s_tx_level_value;
#ifdef CONFIG_G90_TX
static lv_obj_t *s_tx_toggle;
static bool s_tx_display_on;
#endif
static lv_obj_t *s_amp_value;
static lv_obj_t *s_spur_value;
static lv_timer_t *s_refresh_timer;

static void refresh(lv_timer_t *timer);

typedef enum {
    ACT_AF_DOWN = 3,
    ACT_AF_UP,
    ACT_RF_DOWN,
    ACT_RF_UP,
    ACT_PREAMP_TOGGLE,
    ACT_ATTEN_TOGGLE,
    ACT_AGC_TOGGLE,
    ACT_NB_TOGGLE,
    ACT_NB_LEVEL_DOWN,
    ACT_NB_LEVEL_UP,
    ACT_RIT_DOWN,
    ACT_RIT_CLEAR,
    ACT_RIT_UP,
    ACT_TX_LEVEL_DOWN,
    ACT_TX_LEVEL_UP,
    ACT_SPUR_TOGGLE,
    ACT_TX_TOGGLE,
} control_action_t;

static int clamp_int(int value, int low, int high)
{
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

#ifdef CONFIG_G90_TX
static void set_tx_enabled(bool enable)
{
    // Follow the displayed state. A tap intended to turn TX off should
    // never re-arm after a CAT drop cleared the session between refreshes.
    if (enable && audio_tx_output_db() >= KX3_TX_OUTPUT_MIN_DB) return;
    esp_err_t err = enable ? audio_tx_recall_output_db() :
                             audio_tx_set_output_db(KX3_TX_OUTPUT_OFF_DB);
    if (err != ESP_OK) {
        ui_toast("Check G90 link and RX state");
        return;
    }
    if (enable || settings_get_sim_mode_en()) return;

    // Inhibit first, then cancel queued work so re-enabling cannot resume it.
    rtty_tx_stop();  // also stops SSTV and PSK
    voice_tx_stop();
    wspr_tx_disarm();
    wspr_tx_request_abort();
    ft8_robot_stand_down("G90 TX off");
    ft8_qso_abort();
    ft8_qso_resume_forget_all();
    ft8_tx_disarm();
    ft8_tx_request_abort();
}
#endif

static void step_tx_level(bool up)
{
#ifdef CONFIG_G90_TX
    // The ACC mixer has one extra step below the minimum gain for Off.
    int current = audio_tx_output_db();
    int wanted = clamp_int(current + (up ? 1 : -1),
                           KX3_TX_OUTPUT_OFF_DB, KX3_TX_OUTPUT_MAX_DB);
    if (wanted == current) return;
    if (wanted < KX3_TX_OUTPUT_MIN_DB) {
        set_tx_enabled(false);
        return;
    }
    if (audio_tx_set_output_db(wanted) != ESP_OK)
        ui_toast("Check G90 link and RX state");
#else
    (void)up;
    ui_toast("G90 transmit audio disabled");
#endif
}

static void report_request(esp_err_t err)
{
    if (err == ESP_OK) return;
    if (err == ESP_ERR_INVALID_STATE)
        ui_toast("Wait for G90 receive mode");
    else if (err == ESP_ERR_NOT_FINISHED)
        ui_toast("Waiting for G90 readback");
    else
        ui_toast("G90 setting unavailable");
}

static void control_cb(lv_event_t *event)
{
    control_action_t action =
        (control_action_t)(intptr_t)lv_event_get_user_data(event);
    cat_kx3_status_t status;
    cat_get_kx3_status(&status);
    esp_err_t err = ESP_ERR_NOT_FINISHED;

    switch (action) {
    case ACT_SPUR_TOGGLE:
        ui_toast("No G90 spur calibration");
        return;
    case ACT_AF_DOWN:
    case ACT_AF_UP:
        if (status.af_gain_raw == CAT_KX3_UNKNOWN) break;
        err = cat_g90_step_af_gain(action == ACT_AF_UP);
        break;
    case ACT_RF_DOWN:
    case ACT_RF_UP:
        if (status.rf_gain_raw == CAT_KX3_UNKNOWN) {
            ui_toast("Set RF gain on the G90");
            return;
        }
        err = cat_g90_step_rf_gain(action == ACT_RF_UP);
        break;
    case ACT_PREAMP_TOGGLE:
        if (status.preamp_on == CAT_KX3_UNKNOWN) break;
        err = cat_kx3_set_preamp(!status.preamp_on);
        break;
    case ACT_ATTEN_TOGGLE:
        if (status.attenuator_on == CAT_KX3_UNKNOWN) break;
        err = cat_kx3_set_attenuator(!status.attenuator_on);
        break;
    case ACT_AGC_TOGGLE:
        if (status.agc_speed == CAT_KX3_UNKNOWN) break;
        err = cat_g90_set_agc((status.agc_speed + 1) % 4);
        break;
    case ACT_NB_TOGGLE:
        if (status.noise_blanker_on == CAT_KX3_UNKNOWN) break;
        err = cat_kx3_set_noise_blanker(!status.noise_blanker_on);
        break;
    case ACT_NB_LEVEL_DOWN:
    case ACT_NB_LEVEL_UP:
        if (status.noise_blanker_level == CAT_KX3_UNKNOWN) {
            ui_toast("Set NB level on the G90");
            return;
        }
        err = cat_g90_step_nb_level(action == ACT_NB_LEVEL_UP);
        break;
    case ACT_RIT_DOWN:
    case ACT_RIT_UP: {
        if (status.rit_on < 0 || status.rit_offset_hz == CAT_KX3_UNKNOWN) {
            ui_toast("Check RIT on the G90");
            return;
        }
        int current = status.rit_on ? status.rit_offset_hz : 0;
        int wanted = clamp_int(current + (action == ACT_RIT_UP ? 10 : -10),
                               -CAT_RIT_MAX_HZ, CAT_RIT_MAX_HZ);
        // The front panel can leave a positive offset below one button
        // step. Cross through zero before starting negative 10 Hz steps.
        if (current > 0 && wanted < 0) wanted = 0;
        err = cat_kx3_set_rit_hz(wanted);
        break;
    }
    case ACT_RIT_CLEAR:
        if (status.rit_on < 0) {
            ui_toast("Check RIT on the G90");
            return;
        }
        err = cat_kx3_set_rit_hz(0);
        break;
#ifdef CONFIG_G90_TX
    case ACT_TX_TOGGLE:
        set_tx_enabled(!s_tx_display_on);
        refresh(NULL);
        return;
#endif
    case ACT_TX_LEVEL_DOWN:
    case ACT_TX_LEVEL_UP:
        step_tx_level(action == ACT_TX_LEVEL_UP);
        refresh(NULL);
        return;
    default:
        break;
    }
    report_request(err);
}

bool kx3_settings_modal_is_open(void)
{
    return s_modal && !lv_obj_has_flag(s_modal, LV_OBJ_FLAG_HIDDEN);
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    if (!kx3_settings_modal_is_open()) return;

    const bool ready = cat_is_ready();
    const uint32_t hz = cat_get_frequency();
    const char *mode = cat_get_mode_str();
    rx_frame_t f = {0};
    receiver_latest(&f);

    lv_label_set_text(s_cat_value, ready ? "Connected" : "Waiting for G90");
    if (hz) {
        lv_label_set_text_fmt(s_freq_value, "%" PRIu32 ".%03" PRIu32 ".%03" PRIu32 " Hz",
                              hz / 1000000U, (hz / 1000U) % 1000U, hz % 1000U);
    } else {
        lv_label_set_text(s_freq_value, "--");
    }
    lv_label_set_text(s_mode_value, (mode && mode[0]) ? mode : "--");
    lv_label_set_text(s_amp_value, receiver_active() ? "J2 I/Q" :
                      f.state ? f.state : "Waiting for USB");
    cat_kx3_status_t status;
    cat_get_kx3_status(&status);
    if (status.rit_on < 0 || status.rit_offset_hz == CAT_KX3_UNKNOWN)
        lv_label_set_text(s_rit_value, "--");
    else if (status.rit_on) lv_label_set_text_fmt(s_rit_value, "%+d Hz", status.rit_offset_hz);
    else lv_label_set_text(s_rit_value, "Off");
    if (status.af_gain_raw >= 0)
        lv_label_set_text_fmt(s_af_value, "%d%%", (status.af_gain_raw * 100 + 127) / 255);
    else lv_label_set_text(s_af_value, "--");
    if (status.rf_gain_raw >= 0)
        lv_label_set_text_fmt(s_rf_value, "%d%%", 1 + (status.rf_gain_raw * 99 + 127) / 255);
    else lv_label_set_text(s_rf_value, "--");
    lv_label_set_text(s_preamp_value, status.preamp_on < 0 ? "--" : status.preamp_on ? "On" : "Off");
    lv_label_set_text(s_atten_value, status.attenuator_on < 0 ? "--" : status.attenuator_on ? "On" : "Off");
    static const char *const agc[] = {"Off", "Fast", "Slow", "Auto"};
    lv_label_set_text(s_agc_value, (unsigned)status.agc_speed < 4 ? agc[status.agc_speed] : "--");
    if (status.noise_blanker_on < 0) lv_label_set_text(s_nb_value, "--");
    else if (status.noise_blanker_level >= 0)
        lv_label_set_text_fmt(s_nb_value, "%s (%d%%)", status.noise_blanker_on ? "On" : "Off",
                              (status.noise_blanker_level * 100 + 127) / 255);
    else lv_label_set_text(s_nb_value, status.noise_blanker_on ? "On" : "Off");
    lv_label_set_text(s_spur_value, "Unavailable");
#ifdef CONFIG_G90_TX
    int db = audio_tx_output_db();
    s_tx_display_on = db >= KX3_TX_OUTPUT_MIN_DB;
    lv_label_set_text(lv_obj_get_child(s_tx_toggle, 0), s_tx_display_on ? "TX ON" : "TX OFF");
    lv_obj_set_style_bg_color(s_tx_toggle,
                              lv_color_hex(s_tx_display_on ? UI_COLOR_PRIMARY : 0x303946), 0);
    if (!s_tx_display_on) lv_label_set_text(s_tx_level_value, "Off");
    else lv_label_set_text_fmt(s_tx_level_value, "%d dB", db);
#else
    lv_label_set_text(s_tx_level_value, "Disabled");
#endif
}

static void close_cb(lv_event_t *event)
{
    (void)event;
    if (s_refresh_timer) {
        lv_timer_delete(s_refresh_timer);
        s_refresh_timer = NULL;
    }
    if (s_modal) lv_obj_add_flag(s_modal, LV_OBJ_FLAG_HIDDEN);
}

static void swallow_cb(lv_event_t *event)
{
    (void)event;
}

static lv_obj_t *value_label(lv_obj_t *panel, const char *name,
                             int x, int y, int value_x, int value_width)
{
    lv_obj_t *key = lv_label_create(panel);
    lv_label_set_text(key, name);
    lv_obj_set_style_text_font(key, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(key, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_pos(key, x, y);

    lv_obj_t *value = lv_label_create(panel);
    lv_obj_set_width(value, value_width);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(value, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(value, value_x, y - 1);
    return value;
}

static lv_obj_t *small_button(lv_obj_t *panel, const char *text, int x, int y,
                              control_action_t action)
{
    lv_obj_t *button = lv_btn_create(panel);
    lv_obj_set_size(button, 44, 38);
    lv_obj_set_pos(button, x, y - 8);
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_radius(button, 6, 0);
    lv_obj_set_style_pad_all(button, 0, 0);
    lv_obj_add_event_cb(button, control_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)action);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(label);
    return button;
}

static lv_obj_t *control_value(lv_obj_t *panel, const char *name, int y,
                               control_action_t down,
                               control_action_t tap,
                               control_action_t up)
{
    lv_obj_t *key = lv_label_create(panel);
    lv_label_set_text(key, name);
    lv_obj_set_style_text_font(key, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(key, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_pos(key, 545, y);

    const bool has_nudges = down != 0 && up != 0;
    const int value_x = has_nudges ? 790 : 750;
    const int value_width = has_nudges ? 200 : 310;
    if (has_nudges) {
        small_button(panel, LV_SYMBOL_MINUS, 735, y, down);
        small_button(panel, LV_SYMBOL_PLUS, 1010, y, up);
    }

    lv_obj_t *value = lv_label_create(panel);
    lv_obj_set_size(value, value_width, 38);
    lv_obj_set_pos(value, value_x, y - 8);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(value, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(value, lv_color_hex(0x303946), 0);
    lv_obj_set_style_bg_opa(value, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(value, 6, 0);
    lv_obj_set_style_pad_top(value, 7, 0);
    if (tap != 0) {
        lv_obj_add_flag(value, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(value, control_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)tap);
    }
    return value;
}

static lv_obj_t *left_control_value(lv_obj_t *panel, const char *name, int y,
                                    control_action_t down,
                                    control_action_t tap,
                                    control_action_t up)
{
    lv_obj_t *key = lv_label_create(panel);
    lv_label_set_text(key, name);
    lv_obj_set_style_text_font(key, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(key, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_pos(key, 30, y);

    if (down) small_button(panel, LV_SYMBOL_MINUS, 145, y, down);
    if (up) small_button(panel, LV_SYMBOL_PLUS, 445, y, up);

    lv_obj_t *value = lv_label_create(panel);
    lv_obj_set_size(value, 240, 38);
    lv_obj_set_pos(value, 195, y - 8);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(value, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(value, lv_color_hex(0x303946), 0);
    lv_obj_set_style_bg_opa(value, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(value, 6, 0);
    lv_obj_set_style_pad_top(value, 7, 0);
    if (tap != 0) {
        lv_obj_add_flag(value, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(value, control_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)tap);
    }
    return value;
}

static void build(void)
{
    if (s_modal) return;

    s_modal = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(s_modal, 0, 0);
    lv_obj_set_style_bg_color(s_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_modal, UI_OPA_MODAL_SCRIM, 0);
    lv_obj_set_style_border_width(s_modal, 0, 0);
    lv_obj_set_style_radius(s_modal, 0, 0);
    lv_obj_set_style_pad_all(s_modal, 0, 0);
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_modal, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_modal, swallow_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = lv_obj_create(s_modal);
    lv_obj_set_size(panel, 1100, 630);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x1C2128), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_border_width(panel, 2, 0);
    lv_obj_set_style_radius(panel, 12, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(panel);
    lv_label_set_text(title, "G90 settings");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 18);

    lv_obj_t *subtitle = lv_label_create(panel);
    lv_label_set_text(subtitle, "Radio and audio controls");
    lv_obj_set_style_text_font(subtitle, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(subtitle, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 58);

    s_cat_value  = value_label(panel, "CAT",   30, 112, 165, 330);
    s_freq_value = value_label(panel, "Dial", 30, 162, 165, 330);
    s_mode_value = value_label(panel, "Mode",  30, 212, 165, 330);
    s_rit_value = left_control_value(panel, "RIT", 262,
                                     ACT_RIT_DOWN, ACT_RIT_CLEAR, ACT_RIT_UP);
    s_amp_value = left_control_value(panel,"Input",312,0,0,0);

    s_af_value = control_value(panel, "AF gain", 162,
                               ACT_AF_DOWN, 0, ACT_AF_UP);
    s_rf_value = control_value(panel, "RF gain", 212,
                               ACT_RF_DOWN, 0, ACT_RF_UP);
    s_preamp_value = control_value(panel, "Preamp", 262,
                                   0, ACT_PREAMP_TOGGLE, 0);
    s_atten_value = control_value(panel, "Attenuator", 312,
                                  0, ACT_ATTEN_TOGGLE, 0);
    s_agc_value = control_value(panel, "AGC", 362,
                                0, ACT_AGC_TOGGLE, 0);
    s_nb_value = control_value(panel, "Noise blanker", 412,
                               ACT_NB_LEVEL_DOWN, ACT_NB_TOGGLE,
                               ACT_NB_LEVEL_UP);

    lv_obj_t *transport = lv_label_create(panel);
    lv_label_set_text_fmt(transport, "CAT %d baud   |   USB audio %d kHz stereo",
                          KX3_CAT_BAUD_RATE, KX3_AUDIO_SAMPLE_RATE / 1000);
    lv_obj_set_style_text_font(transport, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(transport, lv_color_hex(0xB8C7D9), 0);
    lv_obj_set_pos(transport, 30, 365);

    lv_obj_t *note = lv_label_create(panel);
#ifdef CONFIG_G90_TX
    lv_label_set_text(note, "J2 I/Q   |   J12 CAT   |   J11 ACC\nTap TX OFF to recall the last level.\nUse LINE input with VOX off.");
#else
    lv_label_set_text(note, "J2 supplies I/Q. J12 supplies CAT.\nTX audio and keying are disabled.");
#endif
    lv_obj_set_width(note, 470);
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(note, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(note, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_pos(note, 30, 405);

    s_tx_level_value = control_value(panel, "TX level", 462,
                                     ACT_TX_LEVEL_DOWN, 0,
                                     ACT_TX_LEVEL_UP);
#ifdef CONFIG_G90_TX
    s_tx_toggle = small_button(panel, "TX OFF", 635, 462, ACT_TX_TOGGLE);
    lv_obj_set_width(s_tx_toggle, 90);
    lv_obj_set_style_text_font(lv_obj_get_child(s_tx_toggle, 0), &lv_font_montserrat_18, 0);
#endif

    s_spur_value = control_value(panel, "RX spur filter", 512,
                                 0, ACT_SPUR_TOGGLE, 0);
    lv_obj_t *spur_note = lv_label_create(panel);
    lv_label_set_text(spur_note, "A dash means no G90 readback is available.");
    lv_obj_set_style_text_font(spur_note, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(spur_note, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_pos(spur_note, 30, 508);
    lv_obj_set_width(spur_note, 470);

    lv_obj_t *close = lv_btn_create(panel);
    lv_obj_set_size(close, 300, 60);
    lv_obj_align(close, LV_ALIGN_BOTTOM_MID, 0, -18);
    lv_obj_set_style_bg_color(close, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_radius(close, 8, 0);
    lv_obj_add_event_cb(close, close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_label = lv_label_create(close);
    lv_label_set_text(close_label, LV_SYMBOL_CLOSE "  Close");
    lv_obj_set_style_text_font(close_label, &lv_font_montserrat_26, 0);
    lv_obj_set_style_text_color(close_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_center(close_label);
}

void kx3_settings_modal_show(void)
{
    build();
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_modal);
    refresh(NULL);
    if (!s_refresh_timer) s_refresh_timer = lv_timer_create(refresh, 500, NULL);
}
