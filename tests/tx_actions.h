// Actual CQ callback and arm/disarm code. The message builder, QSO
// handoff, radio responses and UI are simulated. No slot task is started.
#include "ft8_tx.h"
#include "audio/kx3_ftx_protocol.h"
#include "feat/sstv_mode.h"
#define FT8_TX_SEND_LIVE 1
#define FT8_TX_MODE_POLL_TRIES 10
#define FT8_TX_MODE_POLL_MS 100
typedef void lv_event_t;
static ft8_tx_state_t s_state;
static ft8_tx_request_t s_armed;
static uint32_t s_pcm_dial_hz, chosen_dial;
static int s_last_abort_ms, mode_requests;
static bool s_abort_requested, s_last_complete;
static bool qdx_usb_tx_ready(void) { assert(false); return false; }
static char toast[96];
static void lock(void) {}
static void unlock(void) {}
static void ui_toast(const char *msg) { snprintf(toast,sizeof toast,"%s",msg); }
static void identity_config_modal_show(void) { assert(false); }
bool cat_user_pause_active(void) { return false; }
bool cat_kx3_cw_busy(void) { return false; }
const char *cat_get_mode_str(void) {
    if(cat.dial.mode==3) return "CW";
    if(cat.dial.mode==7) return "CW-R";
    return cat_kx3_data_a_fresh() ? "DiGi" : "DiGi-R";
}
void cat_get_kx3_status(cat_kx3_status_t *r) {
    *r=(cat_kx3_status_t){.data_submode=cat_kx3_data_a_fresh()?0:1};
}
uint32_t sstv_mode_dial_hz(void) { return chosen_dial; }
esp_err_t cat_set_mode(const char *mode) {
    mode_requests++;
    cat.dial.mode=!strcmp(mode,"CW") ? 3 : !strcmp(mode,"DiGi-R") ? CIV_LD : CIV_UD;
    return ESP_OK;
}
static void page_mode_request(const char *mode) { cat_set_mode(mode); }
static int dial_calls, refuse_dial;
static bool delay_dial;
uint32_t cat_g90_connection(void) { return token; }
esp_err_t cat_set_frequency_forced(uint32_t hz) {
    assert(!cat_offline && !cat_kx3_is_transmitting() && !sim);
    if (++dial_calls <= refuse_dial) return ESP_FAIL;
    if (!delay_dial) cat.dial.hz = hz;
    return ESP_OK;
}
static void radio_tune_error(esp_err_t err) { assert(err==ESP_ERR_INVALID_ARG); }
int ft8_tx_pick_tone_hz(void) { return 1500; }
int settings_get_ft8_cq_parity(void) { return 0; }
static void ft8_cq_get_active_text(char *out,size_t n) { snprintf(out,n,"CQ N0CALL AA00"); }
bool ft8_tx_build_request_text(const char *msg,int hz,ft8_tx_request_t *out,char *err,size_t n) {
    *out=(ft8_tx_request_t){.protocol=FTX_PROTOCOL_FT8,.kind=FT8_TX_KIND_CQ,.audio_freq_hz=hz};
    return true;
}
static bool ft8_qso_start_cq(const ft8_tx_request_t *r,char *err,size_t n) {
    return ft8_tx_arm(r,err,n);
}
static unsigned cancelled;
static void rtty_tx_stop(void) { cancelled |= 1; }
static void voice_tx_stop(void) { cancelled |= 2; }
static void wspr_tx_disarm(void) { cancelled |= 4; }
static void wspr_tx_request_abort(void) { cancelled |= 8; }
static void ft8_robot_stand_down(const char *reason) { cancelled |= 16; }
static void ft8_qso_abort(void) { cancelled |= 32; }
static void ft8_qso_resume_forget_all(void) { cancelled |= 64; }
void ft8_tx_request_abort(void) { cancelled |= 128; }
#include "tx_actions.inc"

static void check_presets(void) {
    const uint32_t targets[]={14074000,14080000,14078000,14095600};
    for (int i=0;i<4;i++) {
        attach();
        cat.dial.vfo_mode=true;
        current_page=i==3 ? UI_MODE_WSPR : UI_MODE_FT8;
        cat_offline=true;
        dial_calls=0;
        refuse_dial=1;
        assert(ui_sync_digital_radio(targets[i]));
        for(int n=0;n<15;n++) g90_page_mode_tick();
        assert(!dial_calls);
        cat_offline=false;
        g90_page_mode_tick();
        assert(cat.dial.hz==7074000 && cat.dial.mode==1);
        g90_page_mode_tick();
        assert(cat.dial.hz==targets[i] && dial_calls==2);
        g90_page_mode_tick();
        assert(cat.dial.mode==CIV_UD);
        g90_page_mode_tick();
        cat.dial.hz++; cat.dial.mode=1;
        g90_page_mode_tick();
        assert(cat.dial.hz==targets[i]+1 && cat.dial.mode==1);
    }
    refuse_dial=0;
    cat.dial.mode=CIV_UD;
    delay_dial=true;
    dial_calls=0;
    assert(ui_sync_digital_radio(targets[0]));
    assert(ui_sync_digital_radio(targets[1]));
    cat.dial.hz=targets[0]; // prior queued command completes late
    delay_dial=false;
    g90_page_mode_tick();
    assert(cat.dial.hz==targets[1] && dial_calls==3);
    g90_page_mode_tick();
    assert(!s_preset.target);
    delay_dial=true;
    for(int i=0;i<6;i++) {
        dial_calls=0;
        assert(ui_sync_digital_radio(targets[0]));
        assert(dial_calls==1);
        if(i==0) cat.dial.hz++;
        if(i==1) current_page=UI_MODE_PANADAPTER;
        if(i==2) ++token;
        if(i==3) s.flags|=G90_SENSE;
        if(i==4) sim=true;
        if(i==5) ms+=31000;
        g90_page_mode_tick();
        assert(!s_preset.target && dial_calls==1);
        s.flags&=~G90_SENSE; sim=false; current_page=UI_MODE_FT8;
    }
    dial_calls=0;
    assert(!ui_sync_digital_radio(50000000));
    assert(ui_sync_digital_radio(targets[0]));
    for(int n=0;n<20;n++) g90_page_mode_tick();
    assert(dial_calls==G90_MODE_CHECKS && !s_preset.target && strstr(toast,"unconfirmed"));
    delay_dial=false;
    puts("PASS  FT8/FT4/JS8/WSPR preset recovery, stale dial, latest preset, cancellation and retry limit");
}

static void check_tx_level_steps(void) {
    attach();
    assert(tx_service() && !audio_tx_ready());
    set_tx_enabled(true);
    assert(!toast[0] && audio_tx_ready() && audio_tx_output_db()==-33 && !cancelled);
    step_tx_level(true);
    assert(audio_tx_output_db()==-32);
    s_state=FT8_TX_ARMED;
    set_tx_enabled(false);
    assert(cancelled==255 && s_state==FT8_TX_IDLE && !audio_tx_ready());
    set_tx_enabled(false);
    assert(!audio_tx_ready() && !assertions && !opens);
    assert(audio_tx_hold_for_update());
    set_tx_enabled(true);
    assert(toast[0] && !audio_tx_ready());
    toast[0]=0;
    audio_tx_release_update();
    set_tx_enabled(true);
    assert(!toast[0] && audio_tx_output_db()==-32 && s_state==FT8_TX_IDLE);
    set_tx_enabled(false);
    step_tx_level(false);
    assert(!toast[0] && audio_tx_output_db()==-34);
    for (int level=-33; level<=-20; ++level) {
        step_tx_level(true);
        assert(!toast[0] && audio_tx_ready() && audio_tx_output_db()==level);
        set_tx_enabled(false);
        assert(!audio_tx_ready() && audio_tx_output_db()==-34 && !audio_tx_claim_playback());
        set_tx_enabled(true);
        assert(!toast[0] && audio_tx_ready() && audio_tx_output_db()==level);
    }
    for (int tap=0; tap<5; ++tap) step_tx_level(true);
    assert(!toast[0] && audio_tx_output_db()==-20 && audio_tx_ready());
    assert(audio_tx_set_output_db(-19)!=ESP_OK && audio_tx_output_db()==-20);
    assert(audio_tx_set_output_db(-35)==ESP_ERR_INVALID_ARG && audio_tx_output_db()==-20);
    assert(audio_tx_set_output_db(-57)==ESP_ERR_INVALID_ARG && audio_tx_output_db()==-20);
    set_tx_enabled(false);
    set_tx_enabled(true);
    assert(!toast[0] && audio_tx_ready() && audio_tx_output_db()==-20);
    cat_offline=true;
    step_tx_level(false);
    assert(strstr(toast,"Check G90 link") && audio_tx_output_db()==-20);
    cat_offline=false;
    toast[0]=0;
    for (int level=-21; level>=-34; --level) {
        step_tx_level(false);
        assert(!toast[0] && audio_tx_output_db()==level);
    }
    assert(!audio_tx_ready() && !assertions && !opens && !writes);
    puts("PASS  G90 Off, -33 through -20 dB, rejected old gains, repeated + at limit, CAT fault, no keying");
    puts("PASS  TX button recalls all 14 gains, preserves Off and cancels queued work");
}

static void check_tx_recall_session(void) {
    assert(audio_tx_set_output_db(-23)==ESP_OK);
    set_tx_enabled(false);
    cat.dial.value[CIV_RXTX]=1;
    set_tx_enabled(true);
    assert(toast[0] && !audio_tx_ready());
    toast[0]=0;
    cat.dial.value[CIV_RXTX]=0;
    set_tx_enabled(true);
    assert(!toast[0] && audio_tx_output_db()==-23);
    set_tx_enabled(false);
    cat.dial.mode_until=ms;
    assert(tx_service());
    attach();
    assert(tx_service() && !audio_tx_ready());
    set_tx_enabled(true);
    assert(audio_tx_output_db()==-33);
    assert(audio_tx_set_output_db(-20)==ESP_OK);
    set_tx_enabled(false);
    tx_disconnect();
    token++;
    attach();
    assert(tx_service() && !audio_tx_ready());
    set_tx_enabled(true);
    assert(audio_tx_output_db()==-33);
    set_tx_enabled(false);
    assert(!audio_tx_ready() && !assertions && !opens && !writes);
    puts("PASS  TX recall refuses PTT, resets after CAT expiry and USB reconnect while off");
}

static void check_cq(void) {
    attach();
    cat.dial.vfo_mode=true; cat.dial.mode=CIV_LD;
    assert(tx_service());
    cq_btn_cb(NULL);
    assert(strstr(toast,"TX level +") && !mode_requests && s_state==FT8_TX_IDLE);
    toast[0]=0;
    assert(audio_tx_set_output_db(-33)==ESP_OK);
    cq_btn_cb(NULL);
    assert(!toast[0] && mode_requests==1 && cat.dial.mode==CIV_UD);
    assert(s_state==FT8_TX_ARMED && s_armed.want_even_slot && s_armed.audio_freq_hz==1500);
    assert(s_pcm_dial_hz==7074000 && !s_armed.armed_in_sim);
    ft8_tx_disarm();
    const ftx_protocol_t p[]={FTX_PROTOCOL_FT4,FTX_PROTOCOL_JS8,FTX_PROTOCOL_JS8_SLOW,
                              FTX_PROTOCOL_JS8_FAST,FTX_PROTOCOL_JS8_TURBO};
    for(size_t i=0;i<sizeof(p)/sizeof(*p);i++) {
        ft8_tx_request_t r={.protocol=p[i],.kind=FT8_TX_KIND_CQ};
        assert(ft8_tx_arm(&r,toast,sizeof toast) && s_state==FT8_TX_ARMED);
        ft8_tx_disarm();
    }
    tx_disconnect();
    cq_btn_cb(NULL);
    assert(strstr(toast,"USB") && s_state==FT8_TX_IDLE && !assertions && !opens);
    puts("PASS  FT8 CQ touch feedback when off and disconnected, U-D, parity, FT4 and JS8 arm/disarm");
}

static void check_page_modes(void) {
    attach();
    cat.dial.vfo_mode=true;
    int prior=mode_requests;
    current_page=UI_MODE_FT8;
    g90_page_mode_begin();
    cat_offline=true;
    for(int i=0;i<20;i++) g90_page_mode_tick();
    cat_offline=false;
    sim=true;
    g90_page_mode_tick();
    sim=false;
    assert(mode_requests==prior);
    g90_page_mode_tick();
    assert(cat.dial.mode==CIV_UD);
    g90_page_mode_tick();
    cat.dial.mode=1;
    g90_page_mode_tick();
    assert(cat.dial.mode==1); // manual change after confirmation
    current_page=UI_MODE_WSPR;
    g90_page_mode_begin(); g90_page_mode_tick();
    assert(cat.dial.mode==CIV_UD);
    current_page=UI_MODE_CW;
    g90_page_mode_begin(); g90_page_mode_tick();
    assert(cat.dial.mode==3);
    cat.dial.mode=7;
    g90_page_mode_begin(); g90_page_mode_tick();
    assert(cat.dial.mode==7);
    current_page=UI_MODE_RTTY;
    for(int i=RTTY_VAR_RTTY;i<=RTTY_VAR_NAVTEX;i++) {
        variant=i;
        g90_decoder_mode(cat.dial.hz);
        unsigned desired=variant==RTTY_VAR_RTTY ? CIV_LD : CIV_UD;
        assert(cat.dial.mode==desired);
        cat.dial.mode=0; // first write failed
        g90_page_mode_tick();
        assert(cat.dial.mode==desired);
        g90_page_mode_tick();
        assert(!s_page_mode_checks);
    }
    g90_page_mode_begin();
    current_page=UI_MODE_PANADAPTER;
    cat.dial.mode=5;
    g90_page_mode_tick();
    assert(cat.dial.mode==5);
    current_page=UI_MODE_RTTY;
    variant=RTTY_VAR_SSTV;
    puts("PASS  page mode on delayed CAT, retries, manual override, simulation, CW/CW-R and all text decoders");
}
static bool rtty_ready(void) { return cat_kx3_rtty_dial_valid(cat_get_frequency()); }
static void check_other_modes(void) {
    attach();
    cat.dial.vfo_mode=true; cat.dial.mode=CIV_LD; cat.dial.hz=7165000;
    chosen_dial=14230000;
    g90_page_mode_begin();
    g90_page_mode_tick();
    assert(cat.dial.mode==CIV_LD);
    cat.dial.hz=chosen_dial;
    s.flags|=G90_SENSE;
    g90_page_mode_tick();
    assert(cat.dial.mode==CIV_LD);
    s.flags&=~G90_SENSE;
    g90_page_mode_tick();
    assert(cat.dial.mode==CIV_UD);
    int prior=mode_requests;
    g90_page_mode_tick();
    assert(mode_requests==prior);
    chosen_dial=cat.dial.hz=7165000;
    g90_page_mode_tick();
    assert(cat.dial.mode==CIV_LD);
    assert(tx_service() && audio_tx_set_output_db(-33)==ESP_OK);
    assert(audio_tx_claim_playback());
    assert(cat_kx3_rtty_begin(7163900,7164100,rtty_ready)==ESP_OK);
    assert(cat_kx3_rtty_heartbeat(7165000)==ESP_OK);
    assert(cat_kx3_tx_bench_end()==ESP_OK); idle();
    for(int upper=0;upper<2;upper++) {
        cat.dial.mode=upper;
        uint32_t lo=upper ? 7165200 : 7162000;
        uint32_t hi=upper ? 7168000 : 7164800;
        assert(audio_tx_claim_playback());
        assert(cat_kx3_voice_begin(7165000,lo,hi,&cancel)==ESP_OK);
        assert(cat_kx3_media_heartbeat(7165000,upper?'2':'1')==ESP_OK);
        assert(cat_kx3_tx_bench_end()==ESP_OK); idle();
    }
    puts("PASS  SSTV preset sideband follows CAT readback, simulated RTTY L-D and voice LSB/USB release");
}
