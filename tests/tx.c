// Offline replay. No physical CDC, GPIO, audio or networking in this binary.
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "link.h"
typedef int esp_err_t;
enum { ESP_OK, ESP_FAIL, ESP_ERR_INVALID_STATE, ESP_ERR_INVALID_ARG, ESP_ERR_NOT_SUPPORTED, UAC_STREAM_TX };
#include "receiver.h"
#include "cat.h"
#include "audio.h"
#include "bandplan.h"
#define CONFIG_G90_VID 0xcafe
#define CONFIG_G90_PID 0x4011
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
typedef void *uac_host_device_handle_t;
typedef struct { unsigned addr, iface_num, buffer_size; void *callback, *callback_arg; } uac_host_device_config_t;
typedef struct { unsigned addr,type,iface_num,iface_alt_num,VID,PID; } uac_host_dev_info_t;
typedef struct { unsigned format,channels,bit_resolution,sample_freq[1]; } uac_host_dev_alt_param_t;
typedef struct { unsigned channels,bit_resolution,sample_freq; } uac_host_stream_config_t;
static atomic_uint token = 7, failed;
static atomic_bool stopping;
static g90_link_t link;
static civ_t cat;
static g90_device_t bound = {.address=5,.attachment=9};
static g90_status_t s;
static void *cdc = &s, *audio_event;
static unsigned key_fault, assertions, opens, writes, checks;
static int64_t ms;
static int db;
static bool sim, bad_gain, no_sense, lost_ack, abort_open, blocked, disconnected, io_error;
static bool tx_service(void);
static bool attached(void) { return !disconnected; }
static int64_t now_ms(void) { return ms; }
static void sleep_ms(unsigned n) { ms+=n; (void)tx_service(); }
static bool control(uint8_t t,uint8_t op,uint16_t v,uint16_t i,uint16_t n,void *out) {
    assert(t==0xc0 && op==G90_STATUS && n==32);
    memcpy(out,&s,n);
    return true;
}
static g90_io_t io = {control,attached,now_ms,sleep_ms};
bool receiver_latest(rx_frame_t *f) { *f=(rx_frame_t){.dial=cat.dial,.connection=token};return true; }
static void (*during_guard)(void);
bool settings_get_sim_mode_en(void) {
    if(during_guard) during_guard();
    return sim;
}
void settings_set_wspr_tx_en(bool v) { assert(!v); }
bool cat_poll_is_paused(void) { return false; }
static bool cat_offline;
bool cat_is_ready(void) { return !cat_offline; }
uint32_t cat_get_frequency(void) { return cat.dial.hz; }
bool cat_kx3_afsk_a(void) { return ms<cat.dial.mode_until && cat.dial.mode==(cat.dial.vfo_mode ? CIV_LD : 0); }
bool cat_kx3_data_a_fresh(void) { return ms<cat.dial.mode_until && cat.dial.mode==(cat.dial.vfo_mode ? CIV_UD : 1); }
int cat_get_rit_hz(void) { return 0; }
bool tx_band_guard_allows(uint32_t lo,uint32_t hi,const char *what,char *msg,size_t n) {
    ++checks; return !blocked && lo<=hi && bandplan_tx_in_band(lo,hi,BP_REGION_1);
}
static bool key_counts(const char *name,unsigned expected) { return !!(s.flags&G90_PTT)==!!expected; }
static bool check_keys(const char *name) { return key_counts(name,0); }
static int cdc_acm_host_set_control_line_state(void *dev,bool dtr,bool rts) {
    assert(!rts && dev==cdc);
    if(dtr) {
        assert(s.flags==(G90_CAPTURE|G90_PLAYBACK|G90_MUTED|G90_HOST_UNMUTED));
        assert(!blocked && !sim && checks>=2);
        assertions++;
        s.flags |= G90_DTR|G90_PTT|(no_sense?0:G90_SENSE);
        if(lost_ack) return ESP_FAIL;
    } else s.flags &= ~(G90_DTR|G90_PTT|G90_SENSE);
    return ESP_OK;
}
static int uac_host_device_open(const uac_host_device_config_t *c, void **out) {
    assert(c->iface_num==1 && c->addr==5 && (uintptr_t)c->callback_arg==token);
    *out=&db; opens++; return ESP_OK;
}
static int uac_host_get_device_info(void *h,uac_host_dev_info_t *i) {
    *i=(uac_host_dev_info_t){5,UAC_STREAM_TX,1,1,0xcafe,0x4011}; return ESP_OK;
}
static int uac_host_get_device_alt_param(void *h,int a,uac_host_dev_alt_param_t *p) {
    *p=(uac_host_dev_alt_param_t){1,2,16,{48000}};return ESP_OK;
}
static int uac_host_device_start(void *h,const uac_host_stream_config_t *c) {
    s.flags|=G90_PLAYBACK;return ESP_OK;
}
static int uac_host_device_set_mute(void *h,bool mute) {
    if(mute) { s.flags |= G90_MUTED; s.flags &= ~G90_HOST_UNMUTED; }
    else s.flags|=G90_HOST_UNMUTED;
    return ESP_OK;
}
static int uac_host_device_set_volume_db(void *h,int v) {
    assert(v>=-33*256 && v<=-20*256 && v%256==0);
    db=v;return ESP_OK;
}
static int uac_host_device_get_volume_db(void *h,int16_t *v) {*v=db+bad_gain;return ESP_OK;}
static int uac_host_device_tx_begin(void *h) {
    if(abort_open) cat_request_force_rx();
    return ESP_OK;
}
static int uac_host_device_close(void *h) {
    assert(!(s.flags&G90_DTR));s.flags=G90_MUTED|G90_CAPTURE;return ESP_OK;
}
static int uac_host_device_tx_window(void *h,unsigned *p,bool previous) {
    *p=previous ? 1 : 0;
    return ESP_OK;
}
static void observe_pcm(const int16_t *stereo, unsigned frames);
static int uac_host_device_write(void *h,uint8_t *p,unsigned bytes,unsigned ticks) {
    assert(bytes%4==0);
    observe_pcm((const int16_t *)p,bytes/4);
    assert(s.flags&G90_SENSE);writes++;s.flags&=~G90_MUTED;return io_error?ESP_FAIL:ESP_OK;
}
#include "../main/usb/g90_tx.inc"

// Run actual protocol encoders with a virtual FreeRTOS clock. A good
// link renews the three CAT timestamps and rechecks the real status parser.
#include <stdlib.h>
static bool media_priority;
static int media_sessions;
void webserver_tx_priority(bool on_air)
{
    assert(media_priority != on_air);
    media_priority = on_air;
    if (on_air) ++media_sessions;
}
#define ESP_PLATFORM 1
#define CONFIG_UAC_NUM_PACKETS_PER_URB 40
#define CONFIG_UAC_NUM_ISOC_URBS 3
#define heap_caps_malloc(n, caps) malloc(n)
#define heap_caps_free free
#define uxTaskPriorityGet(task) 4
#define vTaskPrioritySet(task,p) ((void)0)
#define xTaskGetTickCount() ms
#define esp_timer_get_time() (ms*1000)
typedef int64_t TickType_t;
static void vTaskDelay(unsigned n) {
    cat.dial.freq_until=cat.dial.mode_until=cat.dial.until[CIV_RXTX]=ms+1500;
    assert(g90_confirm(&link,true));
    sleep_ms(n);
}
static void vTaskDelayUntil(TickType_t *wake, unsigned gap) {
    *wake+=gap;
    if(*wake>ms) vTaskDelay(*wake-ms);
}
#include "../main/audio/g90_tx.c"
static bool active=true,cancel;
static int begin(void) {return cat_kx3_tx_pcm_begin(7074000,7074500,7074530,false,&active,&cancel);}
static void attach(void) {
    s=(g90_status_t){.magic="G90A",.size=32,.version=1,.active=G90_IQ,.requested=G90_IQ,
        .session=2,.state=G90_READY,.flags=G90_CAPTURE|G90_MUTED,.generation=3,.capabilities=0x6f,
        .baud=19200,.rate=48000};
    link=(g90_link_t){.io=&io,.identified=true,.streaming=true,.selected=true,
        .session=2,.generation=3,.capabilities=0x6f};
    cat.dial=(dial_t){.hz=7074000,.mode=1,.freq_until=ms+1500,.mode_until=ms+1500};
    cat.dial.until[CIV_RXTX]=ms+1500;
}
static void arm(void) {
    attach();
    assert(tx_service());
    assert(audio_tx_set_output_db(-33)==ESP_OK && audio_tx_ready());
    assert(audio_tx_claim_playback() && !audio_tx_claim_playback());
}
static void idle(void) {
    audio_tx_release_playback();
    assert(!tx_busy() && !playback && !dtr_attempted && s.flags==(G90_CAPTURE|G90_MUTED));
}
static void measure_start(void);
static void measure_end(const char *name, int expected);
#include "tx_sstv.inc"
#include "tx_actions.h"
#include "tx_levels.inc"

// Reproduce the G90.25 ordering with real playback writes and a fake USB sink.
static void finish_write_next_tick(void) {
    during_guard=NULL;
    ++ms;
    int16_t pcm[960]={0};
    assert(audio_tx_write_frames(pcm,480,10)==ESP_OK);
    assert(progress_ms==(uint32_t)ms);
}

static void check_tx_progress(void) {
    for(int wrap=0;wrap<2;wrap++) {
        if(wrap) ms=(int64_t)UINT32_MAX-50;
        arm();
        cat.dial.hz=7165000;
        cat.dial.vfo_mode=true;
        cat.dial.mode=CIV_LD;
        volatile bool stop=false;
        assert(cat_g90_media_data_begin(7165000,7162600,7163900,true,&stop)==ESP_OK);
        if(wrap) ms=UINT32_MAX;
        else ms+=10;
        during_guard=finish_write_next_tick;
        assert(tx_service() && !during_guard && phase==TX_ON && audio_tx_ready());
        assert(s.flags&G90_SENSE);
        if(wrap) assert(progress_ms==0);
        ms+=500;
        assert(tx_service() && phase==TX_ON);
        ms++;
        assert(tx_service() && phase==TX_IDLE && !audio_tx_ready() && release_ok);
        idle();
    }
    puts("PASS  L-D audio write during guard, clock wrap, 500 ms allowed, 501 ms stalled and PTT released");
}

int main(void) {
    int16_t pcm[960]={0};
    assert(!audio_tx_ready() && !audio_tx_claim_playback() && begin()!=ESP_OK);
    assert(audio_tx_write_frames(pcm,480,5)!=ESP_OK && !opens && !assertions);
    check_registration();
    check_tx_level_steps();
    check_tx_recall_session();
    check_cq();
    arm();
    blocked=true;assert(begin()!=ESP_OK);blocked=false;
    sim=true;assert(begin()!=ESP_OK);sim=false;
    assert(cat_kx3_tx_pcm_begin(7074000,7074500,7074530,true,&active,NULL)!=ESP_OK);
    cancel=true;assert(begin()!=ESP_OK);cancel=false;
    assert(!assertions && !opens);
    bad_gain=true;assert(begin()!=ESP_OK);bad_gain=false;idle();
    arm();abort_open=true;assert(begin()!=ESP_OK);abort_open=false;idle();
    arm();cat.dial.mode=0;assert(begin()!=ESP_OK);idle();
    arm();cat.dial.vfo_mode=true;assert(begin()!=ESP_OK);idle();
    arm();cat.dial.until[CIV_RXTX]=ms;assert(begin()!=ESP_OK);idle();
    assert(!assertions);
    arm();assert(begin()==ESP_OK && assertions==1 && db==-33*256);
    assert(!audio_tx_hold_for_update() && audio_tx_ready() && phase==TX_ON);
    assert(audio_tx_write_frames(pcm,480,5)==ESP_OK && writes==1);
    assert(g90_confirm(&link,true));
    assert(cat_kx3_tx_bench_end()==ESP_OK);idle();
    uint8_t tones[WSPR_NSYM];
    for(int p=0;p<=AUDIO_TX_DIGITAL_JS8_SLOW;p++) {
        kx3_tx_pcm_protocol_t protocol;
        const char *name;
        assert(digital_pcm_protocol(p,&protocol,&name));
        int count = p==AUDIO_TX_DIGITAL_WSPR ? WSPR_NSYM : p==AUDIO_TX_DIGITAL_FT4 ? FT4_NN : FT8_NN;
        for(int i=0;i<count;i++)
            tones[i]=(i*3)%((p==AUDIO_TX_DIGITAL_WSPR || p==AUDIO_TX_DIGITAL_FT4) ? 4 : 8);
        unsigned prior=writes;
        measure_start();
        assert(audio_tx_digital_run(p,tones,count,1500,&cancel));
        measure_end(name,28672);
        assert(writes>prior && (writes-prior)%4==0 && !claimed);
        assert(s_stats.frames_sent==s_stats.total_frames && !s_stats.rx_unconfirmed);
        idle();
    }
    puts("PASS  simulated full FT8, FT4, WSPR and four JS8 PCM streams through real playback API, guard and release");
    check_sstv();
    check_pcm_levels();
    check_presets();
    check_page_modes();
    check_other_modes();
    arm();assert(begin()==ESP_OK);
    set_tx_enabled(false);
    assert(!audio_tx_ready() && cat_force_rx_pending());
    assert(tx_service() && release_ok);
    idle();
    puts("PASS  TX Off stopped simulated playback and released PTT, re-arm requires a fresh action");
    attach();assert(tx_service());
    for (int gain=-33; gain<=-20; ++gain) {
        assert(audio_tx_set_output_db(gain)==ESP_OK);
        set_tx_enabled(false);
        set_tx_enabled(true);
        assert(audio_tx_claim_playback() && begin()==ESP_OK && db==gain*256);
        assert(cat_kx3_tx_bench_end()==ESP_OK);idle();
    }
    puts("PASS  all 14 recalled gains applied to simulated USB playback with readback");
    check_tx_progress();
    arm();assert(begin()==ESP_OK);ms+=501;assert(tx_service() && phase==TX_IDLE && !audio_tx_ready());idle();
    arm();assert(begin()==ESP_OK);cat.dial.hz++;tx_service();idle();
    arm();cat.dial.vfo_mode=true;cat.dial.mode=CIV_UD;
    assert(begin()==ESP_OK);cat.dial.mode=1;tx_service();idle();
    arm();assert(begin()==ESP_OK);cat.dial.mode_until=ms;tx_service();idle();
    arm();assert(begin()==ESP_OK);io_error=true;assert(audio_tx_write_frames(pcm,480,5)!=ESP_OK);tx_service();idle();
    arm();lost_ack=true;assert(begin()!=ESP_OK);lost_ack=false;idle();
    arm();no_sense=true;assert(begin()!=ESP_OK);no_sense=false;idle();
    arm();assert(begin()==ESP_OK);disconnected=true;tx_disconnect();idle();
    assert(!audio_tx_ready() && !audio_tx_claim_playback());
    assert(media_sessions && !media_priority);
    puts("PASS  simulated G90 ACC TX, initial inhibit, claim, guard, gain, STOP, sense, lost ACK, stale CAT, stalled PCM, write error and detach");
}
