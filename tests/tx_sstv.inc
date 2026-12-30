// Included in tx.c with a virtual clock, fake CDC and in-memory USB writes.
#include "media_registration.inc"
#include "feat/sstv_enc.h"
#include "feat/sstv_tx.h"
#define EXT_RAM_BSS_ATTR
#define heap_caps_calloc(n, size, caps) calloc(n, size)
bool cat_kx3_dial_fresh(void) { return cat.dial.hz && ms < cat.dial.freq_until; }
bool cat_kx3_is_transmitting(void) { return !!(s.flags & G90_SENSE); }
bool cat_poll_held_by_other(cat_hold_t me) { return false; }
#include "../main/audio/kx3_media.c"

#include "ui/ui_mode.h"
#include "feat/olivia_mode.h"
#include "sstv_presets.inc"
enum { ESP_ERR_NOT_FOUND=30, ESP_ERR_NO_MEM, pdPASS };
static ui_mode_t current_page=UI_MODE_RTTY;
static rtty_variant_t variant=RTTY_VAR_SSTV;
ui_mode_t ui_mode_get(void) { return current_page; }
bool sstv_mode_active(void) { return variant==RTTY_VAR_SSTV; }
bool wefax_mode_active(void) { return variant==RTTY_VAR_WEFAX; }
bool navtex_mode_active(void) { return variant==RTTY_VAR_NAVTEX; }
bool psk31_mode_active(void) { return variant==RTTY_VAR_PSK31; }
bool olivia_mode_active(void) { return variant==RTTY_VAR_OLIVIA; }
static bool rtty_tx_keyed(void) { return false; }
static int voice_tx_sending(void) { return -1; }
static bool wspr_rx_running(void) { return false; }
static bool sstv_rx_name_ok(const char *name) { return !strcmp(name, "card"); }
static bool sstv_rx_load(const char *name, uint16_t *pix, int *rows) { return false; }
void settings_get_my_callsign(char *out, size_t n) { snprintf(out, n, "N0CALL"); }
void settings_get_my_grid(char *out, size_t n) { snprintf(out, n, "AA00"); }
static void (*before_playback)(void);
#define xTaskCreatePinnedToCore(fn,name,size,arg,prio,task,core) \
    (before_playback ? before_playback() : (void)0, fn(arg), pdPASS)
#define vTaskDelete(task) ((void)0)
#include "sstv_send.inc"

static void check_registration(void) {
    uint8_t addr, iface;
    char err[96];
    attach();
    link.capabilities &= ~G90_CAP_PLAYBACK;
    assert(tx_service() && !psk31_tx_audio(&addr,&iface) && !addr && !iface);
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK && strstr(err,"USB"));
    assert(audio_tx_set_output_db(-33)!=ESP_OK);
    attach();
    assert(tx_service() && tx_service() && !audio_tx_ready());
    assert(!psk31_tx_audio(&addr,&iface) && addr==5 && iface==G90_TX_IF);
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK && strstr(err,"TX level +"));
    assert(audio_tx_hold_for_update() && !audio_tx_hold_for_update());
    assert(audio_tx_set_output_db(-33)==ESP_ERR_INVALID_STATE && !audio_tx_ready());
    tx_disconnect();
    assert(tx_service() && audio_tx_set_output_db(-33)==ESP_ERR_INVALID_STATE);
    audio_tx_release_update();
    assert(audio_tx_set_output_db(-33)==ESP_OK && psk31_tx_audio(&addr,&iface));
    assert(audio_tx_hold_for_update() && !audio_tx_ready());
    assert(!audio_tx_claim_playback() && !audio_tx_hold_for_update());
    assert(audio_tx_output_db()==-33 && strstr(audio_tx_unavailable_reason(),"update"));
    assert(audio_tx_set_output_db(-27)==ESP_ERR_INVALID_STATE);
    assert(audio_tx_recall_output_db()==ESP_ERR_INVALID_STATE);
    assert(!psk31_tx_audio(&addr,&iface) && !opens && !assertions);
    audio_tx_release_update();  // failed upload with the same attachment
    assert(audio_tx_ready() && audio_tx_output_db()==-33);
    assert(audio_tx_claim_playback());
    assert(!audio_tx_hold_for_update() && audio_tx_ready());
    audio_tx_release_playback();
    assert(audio_tx_hold_for_update());
    assert(audio_tx_set_output_db(-34)==ESP_OK);
    audio_tx_release_update();
    assert(!audio_tx_ready() && audio_tx_output_db()==-34);
    assert(audio_tx_set_output_db(-27)==ESP_OK && audio_tx_hold_for_update());
    tx_disconnect();
    assert(tx_service() && !audio_tx_claim_playback());
    audio_tx_release_update();
    assert(!audio_tx_ready() && audio_tx_output_db()==-34);
    puts("PASS  OTA allows enabled idle level, rejects playback, preserves Off or detach on failed update");
    cat.dial.mode_until=ms;
    assert(tx_service() && !psk31_tx_audio(&addr,&iface) && !addr && !iface);
    attach();
    assert(tx_service() && !audio_tx_ready());
    assert(audio_tx_set_output_db(-33)==ESP_OK);
    tx_disconnect();
    assert(!psk31_tx_audio(&addr,&iface) && !addr && !iface);
    bound.address=6; token++;
    assert(tx_service() && !audio_tx_ready());
    assert(audio_tx_set_output_db(-33)==ESP_OK);
    assert(psk31_tx_audio(&addr,&iface) && addr==6 && iface==G90_TX_IF);
    tx_disconnect();
    bound.address=5; token++;
    assert(!claimed && !opens && !assertions && !writes);
    puts("PASS  media registration, no playback, TX Off, CAT expiry and reattach without keying");
}

static void change_sstv_mode(void) { cat.dial.mode=CIV_UD; }
static void change_sstv_dial(void) { cat.dial.hz=7171000; }
static void check_sstv(void) {
    char err[96];
    unsigned before=assertions;
    attach();
    cat.dial.hz=7165000; cat.dial.vfo_mode=true; cat.dial.mode=CIV_LD;
    assert(tx_service() && audio_tx_set_output_db(-33)==ESP_OK);
    cat.dial.mode=CIV_UD;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK && strstr(err,"L-D"));
    cat.dial.mode=CIV_LD;
    cat.dial.hz=14230000;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK && strstr(err,"U-D"));
    cat.dial.mode=CIV_UD;
    cat.dial.hz=14348000; // Top of the signal would exceed the 20 m band.
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK);
    cat.dial.mode=CIV_LD;
    cat.dial.hz=7002000; // Bottom of the signal would fall below 40 m.
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK);
    cat.dial.hz=7165000;
    cat.dial.freq_until=ms;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK);
    cat.dial.freq_until=ms+1500;
    cat.dial.mode_until=ms;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK);
    cat.dial.mode_until=ms+1500;
    blocked=true;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)!=ESP_OK);
    blocked=false;
    // Simulate CAT changes after composing the picture, before the task starts.
    before_playback=change_sstv_mode;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)==ESP_OK && sstv_tx_error()[0]);
    cat.dial.mode=CIV_LD;
    before_playback=change_sstv_dial;
    assert(sstv_tx_send("card",SSTV_R36,err,sizeof err)==ESP_OK && sstv_tx_error()[0]);
    before_playback=NULL;
    assert(assertions==before && !claimed && !tx_busy() && !sstv_tx_keyed());
    puts("PASS  SSTV rejects wrong sideband, crossed band edges, stale CAT, blocked TX and CAT changes during setup");
    const int modes[]={SSTV_R36,SSTV_M1,SSTV_S1};
    assert(sstv_nfreqs==7);
    for(int i=0;i<sstv_nfreqs;i++) {
        const uint32_t dial=sstv_freqs[i];
        const bool lower=dial<10000000;
        const int mode=modes[i%3];
        cat.dial.hz=dial;
        cat.dial.mode=lower ? CIV_LD : CIV_UD;
        unsigned prior=writes, guards=checks;
        measure_start();
        assert(sstv_tx_send("card",mode,err,sizeof err)==ESP_OK);
        measure_end(sstv_modes[mode].name,28672);
        assert(checks>=guards+3 && burst.dial==dial && burst.mode==cat.dial.mode);
        assert(burst.lo==(lower ? dial-2400 : dial+1100));
        assert(burst.hi==(lower ? dial-1100 : dial+2400));
        assert(!sstv_tx_error()[0] && !sstv_tx_keyed() && !claimed && !tx_busy());
        assert(assertions==++before && writes-prior>3500 && (writes-prior)%4==0);
        assert(s.flags==(G90_CAPTURE|G90_MUTED) && s_enc.done);
        printf("PASS  simulated SSTV %s on %u %s, RF %u..%u, %u PCM blocks, returned to RX\n",
               sstv_modes[mode].name,dial,lower?"L-D":"U-D",burst.lo,burst.hi,writes-prior);
    }
}
