// Exercise the real v2.5.1 drawer filter and gain callbacks without LVGL or CAT.
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "kx3_port.h"

typedef struct { int code, value; } lv_event_t;
typedef lv_event_t lv_obj_t;
enum { LV_EVENT_RELEASED=1, ESP_OK=0 };
#define lv_event_get_target(e) (e)
#define lv_event_get_code(e) ((e)->code)
#define lv_slider_get_value(e) ((e)->value)
#define lv_label_set_text_fmt(label, ...) snprintf(label, sizeof(label), __VA_ARGS__)
#define ui_toast(...) (++errors)
static char s_lbl_af[48], s_lbl_rf[48];
static int af, rf, writes, fail, errors, refreshes, resets;
static void refresh(void) { ++refreshes; }
static void ui_flat_mode_reset(void) { ++resets; }
static int cat_kx3_set_af_gain_raw(int n) { ++writes; af=n; return fail; }
static int cat_g90_set_rf_gain_raw(int n) { ++writes; rf=n; return fail; }
#include "atlas_controls.inc"

int main(void)
{
    assert(drawer_section_supported(DRAWER_SEC_TERM));
    assert(drawer_section_supported(DRAWER_SEC_SOUND));
    assert(drawer_section_supported(DRAWER_SEC_INPUT));
    assert(drawer_section_supported(DRAWER_SEC_WSPRTX));
    assert(!drawer_section_supported(DRAWER_SEC_QDXMODEL));
    assert(!drawer_section_supported(DRAWER_SEC_TUNE2));
    assert(!drawer_section_supported(DRAWER_SEC_OUTPWR));
    assert(!drawer_section_supported(DRAWER_SEC_SWRLIM));
    lv_event_t e = {0, 126};
    af_cb(&e);
    rf_cb(&e);
    assert(!writes && !strcmp(s_lbl_rf, "G90 RF gain  50%"));
    e.code = LV_EVENT_RELEASED;
    for (int i = 0; i <= 255; ++i) {
        e.value = i;
        af_cb(&e);
        rf_cb(&e);
        assert(af == i && rf == i);
        char expected[48];
        snprintf(expected, sizeof expected, "G90 AF gain  %d%%", (i*100+127)/255);
        assert(!strcmp(s_lbl_af, expected));
        snprintf(expected, sizeof expected, "G90 RF gain  %d%%", 1+(i*99+127)/255);
        assert(!strcmp(s_lbl_rf, expected));
    }
    assert(writes == 512 && resets == 256 && !errors);
    fail = 1;
    af_cb(&e);
    rf_cb(&e);
    assert(writes == 514 && resets == 256 && refreshes == 2 && errors == 2);
    puts("PASS  Atlas G90 drawer, AF/RF preview, 256 gain codes, release-only writes and refusal refresh");
}
