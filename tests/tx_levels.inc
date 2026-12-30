// Meter the real encoder output at the mock USB sink, before the ACC gain.
// Keep modulation dips and ramps in the RMS, excluding final zero padding.
#include "audio/kx3_rtty_pcm.h"
#include "feat/psk31_tx_core.h"

static struct {
    bool active;
    int peak;
    unsigned frames, last;
    double energy;
    int pending;
    float source[FRAMES];
} meter;

static void measure_start(void) {
    assert(!meter.active && audio_tx_output_db()==-33);
    memset(&meter,0,sizeof meter);
    meter.active=true;
}

static void observe_pcm(const int16_t *stereo, unsigned frames) {
    if(!meter.active) return;
    assert(db==-33*256);
    assert(meter.pending<=(int)frames);
    for(unsigned i=0;i<frames;i++) {
        int v=stereo[2*i];
        assert(v==stereo[2*i+1]);
        // Check the complete PSK and Olivia envelope, including quiet
        // symbols. Block normalization would change these samples.
        if(i<(unsigned)meter.pending) {
            float x=fmaxf(-1,fminf(1,meter.source[i]));
            assert(fabsf(v-28672.0f*x)<1.0f);
        }
        if(abs(v)>meter.peak) meter.peak=abs(v);
        meter.energy+=(double)v*v;
        meter.frames++;
        if(v) meter.last=meter.frames;
    }
    meter.pending=0;
}

static void measure_end(const char *name, int expected) {
    assert(meter.active && meter.last && meter.energy>0 && !meter.pending);
    meter.active=false;
    double rms=sqrt(meter.energy/meter.last);
    printf("PCM  %-17s ACC=%d dB peak=%5d peak_dBFS=%7.3f RMS_dBFS=%7.3f frames=%u\n",
           name,db/256,meter.peak,20*log10(meter.peak/32768.0),20*log10(rms/32768.0),meter.last);
    assert(meter.peak<=expected && meter.peak>=expected-2);
}

static psk31_txc_t level_psk;
static olivia_tx_t level_olivia;
static int save_samples(float *p,int n) {
    assert(n>=0 && n<=FRAMES && !meter.pending);
    memcpy(meter.source,p,n*sizeof(*p));
    return meter.pending=n;
}
static int fill_psk(float *p,int n) {
    return save_samples(p,psk31_txc_fill(&level_psk,p,n,0,NULL,NULL));
}
static int fill_olivia(float *p,int n) {
    return save_samples(p,olivia_tx_fill(&level_olivia,p,n,0,NULL,NULL));
}
static int fill_voice(float *p,int n) {
    // Full-scale input to the same converter as recorded speech.
    for(int i=0;i<n/2;i++) p[i]=(i&1)? -1.0f : 1.0f;
    return n/2;
}
static bool level_page(void) { return true; }
static void measure_media(const char *name, int (*fill)(float *,int), char ssb) {
    attach();
    cat.dial.vfo_mode=true;
    bool lower=ssb=='1';
    cat.dial.mode=ssb ? !lower : CIV_UD;
    assert(tx_service() && audio_tx_set_output_db(-33)==ESP_OK && audio_tx_claim_playback());
    const kx3_media_t m={
        .dial=cat.dial.hz,.lo=lower?cat.dial.hz-2100:cat.dial.hz+900,
        .hi=lower?cat.dial.hz-900:cat.dial.hz+2100,
        .ssb=ssb,.stop=&cancel,.on_page=level_page,.fill=fill
    };
    char err[96]="";
    measure_start();
    kx3_media_run(&m,err,sizeof err);
    assert(!*err);
    measure_end(name,ssb ? 16383 : 28672);
    idle();
}

static int level_code(void *p) {
    int *i=p;
    if(*i>=16) return -1;
    int code=(*i * 7) & 31;
    (*i)++;
    return code;
}
static void check_pcm_levels(void) {
    const char *text="CQ CQ DE N0CALL N0CALL TEST";
    for(int fast=0;fast<=1;fast++) {
        psk31_txc_init(&level_psk,48000,1500);
        psk31_txc_set_fast(&level_psk,fast,48000,1500);
        assert(psk31_txc_push(&level_psk,text));
        psk31_txc_end(&level_psk);
        measure_media(fast?"PSK63":"PSK31",fill_psk,0);
    }
    for(int i=0;i<olivia_nmodes;i++) {
        olivia_mode_t o=olivia_modes[i];
        char label[32];
        snprintf(label,sizeof label,"Olivia %d/%d",o.tones,o.bw);
        olivia_tx_init(&level_olivia,48000,1500,o.tones,o.bw);
        assert(olivia_tx_push(&level_olivia,text));
        olivia_tx_end(&level_olivia);
        measure_media(label,fill_olivia,0);
    }
    measure_media("Voice USB",fill_voice,'2');
    measure_media("Voice LSB",fill_voice,'1');
    attach();
    cat.dial.vfo_mode=true;
    cat.dial.mode=CIV_LD;
    assert(tx_service() && audio_tx_set_output_db(-33)==ESP_OK && audio_tx_claim_playback());
    assert(cat_kx3_rtty_begin(cat.dial.hz-2295,cat.dial.hz-2125,rtty_ready)==ESP_OK);
    kx3_rtty_pcm_t pcm;
    assert(kx3_rtty_pcm_init(&pcm,45.45f,2125,2295));
    measure_start();
    int next=0;
    while(!pcm.done) {
        int16_t block[2*KX3_RTTY_BLOCK]={0};
        int done;
        kx3_rtty_pcm_render(&pcm,level_code,&next,block,KX3_RTTY_BLOCK,&done);
        assert(audio_tx_write_frames(block,KX3_RTTY_BLOCK,10)==ESP_OK);
        vTaskDelay(10);
    }
    assert(cat_kx3_tx_bench_end()==ESP_OK);
    measure_end("RTTY",28672);
    idle();
}
