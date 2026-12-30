// See ota_modal.h.

#include "ota_modal.h"
#include "ui_theme.h"
#include "ui.h"
#include "display.h"
#include "net/ota_update.h"
#include "util/status.h"
#include "storage/settings.h"   /* settings_set_wspr_en() - the hidden unlock */
#include "wspr_rx.h"            /* wspr_feature_enabled(), wspr_rx_stop() */
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "ota_modal";

static lv_obj_t   *s_modal   = NULL;
static lv_obj_t   *s_panel   = NULL;
static lv_obj_t   *s_title   = NULL;
static lv_obj_t   *s_body    = NULL;
static lv_obj_t   *s_bar     = NULL;   // progress, shown only while downloading
static lv_obj_t   *s_ok_btn  = NULL;
static lv_obj_t   *s_ok_lbl  = NULL;
static lv_obj_t   *s_no_btn  = NULL;
static lv_obj_t   *s_no_lbl  = NULL;
static lv_timer_t *s_timer   = NULL;
static bool        s_open    = false;

// File selection happens in the browser. Only a verified update can restart.
static bool s_ready;

static void close_modal(void);   /* used by the hidden unlock below */

/* ---- THE HIDDEN UNLOCK: seven taps on the version line ----------------
 *
 * WSPR ships on the main track switched off (wspr_rx.h). This is how it is
 * switched on from the DEVICE, with no laptop and nothing on screen that hints
 * it exists: the Android developer-options idiom, seven taps inside three
 * seconds on the line that names the running build.
 *
 * ⛔ IT LIVES HERE, NOT ON THE BOTTOM BAR, AND THE FIRST ATTEMPT PROVED WHY.
 * It was first attached to the bottom-bar version label on the reasoning that
 * a tap there "does nothing when no update is pending" - which is wrong.
 * status.c makes that label tappable in the normal state too, offering a
 * check-now, so tap ONE opened this very window and taps two to seven landed
 * on it instead of the label. The device log showed three taps arriving nine
 * and four seconds apart, one per dismissal. Reading the code and inferring
 * the state is what produced that; the running device settled it in seconds.
 *
 * Here the modal is already open and covers the screen, so the count fights no
 * existing gesture - and this is where the idiom actually belongs anyway
 * (Settings -> About -> tap the build number), not on a status bar.
 *
 * ⚠ UI_FLAG_NOT_HOT keeps the mouse pointer WHITE over this label. Everywhere
 * else that flag means "a surface you drag or dismiss"; here it means "do not
 * advertise". That is a deliberate exception to the pointer-honesty rule, and
 * it is the whole point of a hidden control - a green pointer would announce
 * it to anyone with a mouse.
 *
 * ⚠ It TOGGLES, and the toast always says which way it went, so a unit can be
 * put back into the hidden state without a laptop. No reboot: every gate reads
 * wspr_feature_enabled() live, and a warm reset with the radio attached is the
 * documented #74 trigger - unlocking must not wedge the QMX.
 */
#define UNLOCK_TAPS       7
#define UNLOCK_WINDOW_MS  3000

static uint32_t s_unlock_first_ms;
static int      s_unlock_taps;

static void unlock_tap_cb(lv_event_t *e)
{
    (void)e;
    const uint32_t now = lv_tick_get();
    if (s_unlock_taps == 0 || (now - s_unlock_first_ms) > UNLOCK_WINDOW_MS) {
        s_unlock_first_ms = now;
        s_unlock_taps = 1;
        return;
    }
    if (++s_unlock_taps < UNLOCK_TAPS) return;
    s_unlock_taps = 0;

    const bool on = !wspr_feature_enabled();
    settings_set_wspr_en(on);
    if (!on && ui_mode_get() == UI_MODE_WSPR) {
        wspr_rx_stop();
        ui_request_base_mode_m(UI_MODE_PANADAPTER);
    }
    ESP_LOGW("ota_modal", "hidden unlock: WSPR %s by %d taps on the version line",
             on ? "ENABLED" : "hidden", UNLOCK_TAPS);
    close_modal();
    ui_toast(on ? "WSPR unlocked - swipe left from FT8"
                : "WSPR hidden again");
}

static void close_modal(void)
{
    s_open = false;
    if (s_timer) { lv_timer_del(s_timer); s_timer = NULL; }
    if (s_modal) lv_obj_add_flag(s_modal, LV_OBJ_FLAG_HIDDEN);
    ui_kbd_set_buttons(NULL, NULL);
}

static void later_btn_cb(lv_event_t *e)
{
    (void)e;
    // Dismiss does NOT cancel a download in flight. This is a window, not a
    // switch; closing it would have to either abort the transfer (throwing away
    // bandwidth the operator already spent) or silently keep going, and only
    // one of those is honest. The bottom-bar line keeps saying where things
    // stand either way, and tapping it reopens this window.
    ESP_LOGI(TAG, "closed by the operator");
    status_ota_ready_ack();   // seen it - the bar can stop breathing
    close_modal();
}

static void do_restart(void)
{
    if (!ota_update_restart_allowed()) return;
    ESP_LOGW(TAG, "operator confirmed restart into the new firmware");
    if (s_title) lv_label_set_text(s_title, "Restarting");
    if (s_body)  lv_label_set_text(s_body,  "");
    if (s_ok_btn) lv_obj_add_flag(s_ok_btn, LV_OBJ_FLAG_HIDDEN);
    lv_refr_now(NULL);                   // paint it before we stop painting anything

    // GO DARK BEFORE RESTARTING. display_init() sets the backlight to 0 so an
    // uninitialised panel is never shown, but that is ~2-3 s into boot; across
    // esp_restart() the backlight simply stays on from the previous run and
    // lights up a panel with nothing in it. The operator saw that as "a clear
    // cyan screen for 2-3 seconds" and rightly called it intrusive.
    vTaskDelay(pdMS_TO_TICKS(400));
    display_set_brightness(0);
    vTaskDelay(pdMS_TO_TICKS(80));
    esp_restart();
}

static void ok_btn_cb(lv_event_t *e)
{
    (void)e;
    if (s_ready) do_restart();
}

// Re-read the world and re-render. Runs on the modal's own timer AND on open,
// so there is exactly one place that decides what this window says.
static void refresh(void)
{
    if (!s_open || !s_modal) return;

    int  pct = 0;
    char msg[128] = {0};
    ota_state_t st = ota_update_get_state(&pct, msg, sizeof(msg));

    char latest[32] = {0};
    ota_update_get_target_version(latest, sizeof(latest));
    char title[64], body[192];
    uint32_t ok_col = 0x2E7D46;
    const char *ok_text = NULL;
    s_ready = st == OTA_DONE && ota_update_restart_allowed();
    if (st == OTA_DONE) {
        snprintf(title, sizeof(title), "%s is ready", latest);
        snprintf(body, sizeof(body), "%s", s_ready
                 ? "Update verified.\nRestart the Tab5 to finish."
                 : "Update verified.\nFinish the QSO and turn WSPR TX off to restart.");
        if (s_ready) ok_text = "Restart now";
    } else if (st == OTA_RUNNING) {
        snprintf(title, sizeof(title), "Updating  %d%%", pct);
        snprintf(body, sizeof(body), "Keep the Tab5 powered on.");
    } else {
        snprintf(title, sizeof(title), "%s", st == OTA_FAILED ? "Update failed" : "G90 firmware updates");
        snprintf(body, sizeof(body), "%s\nSelect a signed .g90 file on the Tab5 web page.",
                 msg[0] ? msg : esp_app_get_description()->version);
    }

    lv_label_set_text(s_title, title);
    lv_label_set_text(s_body,  body);

    if (st == OTA_RUNNING) {
        lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
        lv_bar_set_value(s_bar, pct, LV_ANIM_OFF);   // no animation: ~13 fps, see CLAUDE.md
    } else {
        lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
    }

    if (ok_text) {
        lv_label_set_text(s_ok_lbl, ok_text);
        lv_obj_set_style_bg_color(s_ok_btn, lv_color_hex(ok_col), 0);
        lv_obj_clear_flag(s_ok_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_ok_btn, LV_OBJ_FLAG_HIDDEN);
    }

    // The dismiss button says what dismissing means in this state.
    // "Dismiss", not "Later" - Don N2VGU: "Later" reads as scheduling
    // something, and this button does one thing, which is close the window.
    lv_label_set_text(s_no_lbl, (st == OTA_RUNNING) ? "Close" : "Dismiss");
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    refresh();
}

static void modal_build(void)
{
    if (s_modal) return;
    lv_obj_t *scr = lv_screen_active();

    s_modal = lv_obj_create(scr);
    lv_obj_set_size(s_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_pos(s_modal, 0, 0);
    lv_obj_set_style_bg_color(s_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_modal, UI_OPA_MODAL_SCRIM, 0);
    lv_obj_set_style_border_width(s_modal, 0, 0);
    lv_obj_set_style_radius(s_modal, 0, 0);
    lv_obj_set_style_pad_all(s_modal, 0, 0);
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_modal, UI_FLAG_NOT_HOT);   // a scrim you dismiss, not a control
    lv_obj_add_flag(s_modal, LV_OBJ_FLAG_HIDDEN);

    s_panel = lv_obj_create(s_modal);
    lv_obj_set_size(s_panel, 760, 400);
    // Centred, but nudged DOWN. The top-bar Band/Mode/BW/Zoom hit zones are
    // direct children of the screen and are foregrounded above every overlay -
    // the reverse-creation-order trap documented in ui.c, which already cost
    // the Reader its own header buttons. Keeping the whole panel below them
    // means nothing here can be swallowed.
    lv_obj_align(s_panel, LV_ALIGN_CENTER, 0, 40);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(0x1c2128), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_panel, lv_color_hex(0x555555), 0);
    lv_obj_set_style_border_width(s_panel, 2, 0);
    lv_obj_set_style_radius(s_panel, 10, 0);
    lv_obj_set_style_pad_all(s_panel, 24, 0);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    s_title = lv_label_create(s_panel);
    lv_label_set_text(s_title, "");
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_48, 0);
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, 0);

    s_body = lv_label_create(s_panel);
    lv_label_set_text(s_body, "");
    lv_obj_set_style_text_color(s_body, lv_color_hex(UI_COLOR_TEXT_SECONDARY), 0);
    lv_obj_set_style_text_font(s_body, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_align(s_body, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_body, 700);
    lv_obj_align(s_body, LV_ALIGN_TOP_MID, 0, 80);
    /* The hidden unlock - see the note above. NOT_HOT so the mouse pointer
     * stays white and never advertises it. */
    lv_obj_add_flag(s_body, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_body, UI_FLAG_NOT_HOT);
    lv_obj_add_event_cb(s_body, unlock_tap_cb, LV_EVENT_CLICKED, NULL);

    s_bar = lv_bar_create(s_panel);
    lv_obj_set_size(s_bar, 640, 18);
    lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, 176);
    lv_bar_set_range(s_bar, 0, 100);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x30363d), 0);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0xFFC060), LV_PART_INDICATOR);
    lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);

    s_ok_btn = lv_btn_create(s_panel);
    lv_obj_set_size(s_ok_btn, 360, 84);
    lv_obj_align(s_ok_btn, LV_ALIGN_BOTTOM_MID, 0, -92);
    lv_obj_set_style_radius(s_ok_btn, 8, 0);
    lv_obj_add_event_cb(s_ok_btn, ok_btn_cb, LV_EVENT_CLICKED, NULL);
    s_ok_lbl = lv_label_create(s_ok_btn);
    lv_label_set_text(s_ok_lbl, "");
    lv_obj_set_style_text_color(s_ok_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(s_ok_lbl, &lv_font_montserrat_28, 0);
    lv_obj_center(s_ok_lbl);

    s_no_btn = lv_btn_create(s_panel);
    lv_obj_set_size(s_no_btn, 240, 72);
    lv_obj_align(s_no_btn, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(s_no_btn, lv_color_hex(0x30363d), 0);
    lv_obj_set_style_border_color(s_no_btn, lv_color_hex(0x555555), 0);
    lv_obj_set_style_border_width(s_no_btn, 2, 0);
    lv_obj_set_style_radius(s_no_btn, 8, 0);
    lv_obj_add_event_cb(s_no_btn, later_btn_cb, LV_EVENT_CLICKED, NULL);
    s_no_lbl = lv_label_create(s_no_btn);
    lv_label_set_text(s_no_lbl, "Dismiss");
    lv_obj_set_style_text_color(s_no_lbl, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(s_no_lbl, &lv_font_montserrat_24, 0);
    lv_obj_center(s_no_lbl);

    // Enter/Esc from the snap-on keyboard, same as every other modal here.
    ui_kbd_set_buttons(s_ok_btn, s_no_btn);
}

void ota_modal_show(void)
{
    modal_build();
    if (s_open) return;
    s_open = true;
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_modal);
    ui_kbd_set_buttons(s_ok_btn, s_no_btn);   // Enter = the action, Esc = Dismiss
    refresh();
    // 500 ms: fast enough that a percentage looks live, slow enough to be
    // free. Only exists while the window is open.
    if (!s_timer) s_timer = lv_timer_create(timer_cb, 500, NULL);
    ESP_LOGI(TAG, "opened");
}

bool ota_modal_is_open(void) { return s_open; }
