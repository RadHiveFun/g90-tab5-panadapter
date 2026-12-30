// Explicit expected frames for every writable receiver setting, separate
// from the implementation tables. These are simulated, not bench captures.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "civ.h"
static const uint8_t ack[]={0xfe,0xfe,0xe0,0x70,0xfb,0xfd};
static const uint8_t nak[]={0xfe,0xfe,0xe0,0x70,0xfa,0xfd};

static void check_settings(void)
{
    const struct { uint8_t field; int wanted; size_t n; uint8_t wire[5]; } cases[] = {
        {CIV_AF,255,4,{0x14,0x01,0x02,0x55}}, {CIV_RF,89,4,{0x14,0x02,0,0x89}},
        {CIV_PRE,1,3,{0x16,0x02,1}}, {CIV_ATT,1,2,{0x11,1}},
        {CIV_AGC,3,3,{0x16,0x12,3}}, {CIV_NB,0,3,{0x16,0x22,0}},
        {CIV_NBL,100,4,{0x14,0x12,1,0}}, {CIV_WPM,157,4,{0x14,0x0c,1,0x57}},
        {CIV_RIT,-500,5,{0x21,0,0,5,1}}, {CIV_RIT,500,5,{0x21,0,0,5,0}},
        {CIV_RIT,-10,5,{0x21,0,0x10,0,1}}, {CIV_RIT,10,5,{0x21,0,0x10,0,0}},
        {CIV_RIT,0,5,{0x21,0,0,0,0}},
    };
    uint8_t out[CIV_MAX];
    for (size_t i=0; i<sizeof cases/sizeof *cases; ++i) {
        civ_t cat = {.extended=true, .dial={.freq_until=1400,.mode_until=1400}};
        unsigned field = cases[i].field;
        int v = cases[i].wanted;
        assert(!civ_tune(&cat, 0, field, v));
        cat.dial.until[field]=3000;
        cat.dial.until[CIV_RIT_ON]=3000;
        assert(civ_tune(&cat, 0, field, v));
        size_t n=civ_next(&cat, 0, out);
        assert(n==cases[i].n+5 && !memcmp(out+4,cases[i].wire,n-5));
        assert(civ_packet_valid(&cat,out,n));
        uint8_t rx[CIV_MAX];
        memcpy(rx,out,n);
        rx[2]=0xe0; rx[3]=0x70;
        if (field==CIV_ATT) rx[5]=0x0c;
        out[4]=0x1c;
        assert(!civ_packet_valid(&cat,out,n));
        if (field==CIV_ATT) civ_feed(&cat,10,rx,n);
        else civ_feed(&cat,10,ack,sizeof ack);
        assert(cat.result==TUNE_WAIT && !cat.writing);
        size_t query=civ_next(&cat, 12,out);
        assert(query==(field==CIV_ATT ? 6 : 7) && !memcmp(out+4,rx+4,query-5));
        if (field==CIV_RF) {
            rx[7]=0x8a;
            civ_feed(&cat,14,rx,n);
            assert(cat.pending==field && cat.result==TUNE_WAIT);
            rx[7]=0x89;
        }
        if (field==CIV_RIT && v==-500) rx[7]=0xfb;
        if (field==CIV_RIT && v==-10) rx[6]=0xf0;
        civ_feed(&cat,18,rx,n);
        assert(cat.dial.value[field]==v);
        if (field==CIV_RIT) {
            assert(!cat.setter && !cat.verify);
            assert(cat.dial.value[CIV_RIT_ON] == (v != 0));
            assert(cat.dial.until[CIV_RIT_ON] == cat.dial.until[CIV_RIT]);
        }
        assert(cat.result==TUNE_OK);
    }
    assert(!civ_writable(CIV_RXTX,1) && !civ_writable(CIV_SMETER,0));
    assert(!civ_writable(CIV_RIT,-501) && !civ_writable(CIV_RIT,501));
    assert(!civ_writable(CIV_RIT_ON,1) && !civ_writable(CIV_AF,256));
    civ_t cat = {.extended=true,.dial={.freq_until=1500,.mode_until=1500}};
    cat.dial.until[CIV_RF]=12000;
    assert(civ_tune(&cat,0,CIV_RF,100) && civ_next(&cat,0,out)==9);
    civ_feed(&cat,10,nak,sizeof nak);
    assert(cat.result==TUNE_FAILED && !cat.verify && !cat.dial.until[CIV_RF] && cat.retry_after[CIV_RF]>10000);
    assert(!civ_tune(&cat,15,CIV_RF,101));
    puts("PASS  AF/RF, PRE, ATT, AGC, NB, speed, signed G90 RIT and zero clear, malformed BCD, NAK and TX rejection");
}

static void check_rit(void)
{
    uint8_t out[CIV_MAX];
    const uint8_t ambiguous[]={0xfe,0xfe,0xe0,0x70,0x21,0,0xff,0xff,1,0xfd};
    const uint8_t zero[]={0xfe,0xfe,0xe0,0x70,0x21,0,0,0,0,0xfd};
    civ_t c={.extended=true, .pending=CIV_RIT, .verify=CIV_RIT, .wanted=-101, .deadline=250,
             .dial={.freq_until=1500,.mode_until=1500}};
    civ_feed(&c,1,ambiguous,sizeof ambiguous);
    assert(c.result==TUNE_FAILED && c.dial.value[CIV_RIT]==CIV_RIT_UNKNOWN);
    assert(c.dial.value[CIV_RIT_ON] && !civ_tune(&c,2,CIV_RIT,-111));
    assert(civ_tune(&c,2,CIV_RIT,0) && civ_next(&c,3,out)==10);
    civ_feed(&c,4,ack,sizeof ack);
    assert(c.result==TUNE_WAIT && civ_next(&c,5,out)==7);
    civ_feed(&c,6,zero,sizeof zero);
    assert(c.result==TUNE_OK && !c.dial.value[CIV_RIT_ON]);
    assert(civ_tune(&c,7,CIV_RIT,10) && civ_next(&c,7,out)==10);
    civ_feed(&c,8,ack,sizeof ack);
    assert(civ_next(&c,9,out)==7);
    civ_feed(&c,10,zero,sizeof zero);
    assert(c.result==TUNE_FAILED && c.mismatch==CIV_RIT);
    // Simulate supported dial traffic around two unanswered legacy probes.
    c=(civ_t){.extended=true,.dial={.freq_until=90000,.mode_until=90000}};
    int probes=0;
    for(int ms=0;ms<60000;ms+=50) {
        size_t n=civ_next(&c,ms,out);
        if(!n) continue;
        if(out[4]==0x21) {
            assert(n==7 && out[5]==0);
            ++probes;
            civ_feed(&c,ms+10,out,n);
        } else c.pending=0;
    }
    assert(probes==2 && c.rit_misses==2 && c.timeouts==2);
    c.dial.freq_until=0;
    civ_next(&c,60000,out);
    assert(!c.rit_misses && !c.dial.until[CIV_RIT_ON] && !c.dial.until[CIV_RIT]);
    puts("PASS  21 00 readback, ambiguous negative, clear, mismatch, bounded echo-only polling and reconnect");
}

static void check_rit_digits(void)
{
    const uint8_t neg_tens[]={0,0xf0,0xe0,0xd0,0xc0,0xb0,0xa0,0x90,0x80,0x70};
    const uint8_t neg_hundreds[]={0,0xff,0xfe,0xfd,0xfc,0xfb};
    uint8_t out[CIV_MAX];
    for (int hz=-500;hz<=500;++hz) {
        if (hz<0 && hz%10) {
            assert(!civ_writable(CIV_RIT,hz));
            continue;
        }
        int abs_hz=hz<0 ? -hz : hz;
        unsigned tens=abs_hz/10%10, hundreds=abs_hz/100;
        uint8_t low=tens*16+abs_hz%10;
        uint8_t wire[]={0xfe,0xfe,0xe0,0x70,0x21,0,
            hz<0 ? neg_tens[tens] : low, hz<0 ? neg_hundreds[hundreds] : hundreds,
            hz<0,0xfd};
        for (size_t split=0;split<=sizeof wire;++split) {
            civ_t c={.extended=true,.dial={.freq_until=1500,.mode_until=1500}};
            c.dial.until[CIV_RIT]=12000;
            assert(civ_tune(&c,0,CIV_RIT,hz) && civ_next(&c,0,out)==10);
            assert(out[4]==0x21 && out[5]==0 && out[6]==low && out[7]==hundreds && out[8]==(hz<0));
            civ_feed(&c,10,ack,sizeof ack);
            assert(civ_next(&c,20,out)==7 && out[4]==0x21 && out[5]==0);
            civ_feed(&c,30,out,7);
            assert(c.result==TUNE_WAIT);
            civ_feed(&c,40,wire,split);
            civ_feed(&c,50,wire+split,sizeof wire-split);
            assert(c.result==TUNE_OK && !c.setter && c.dial.value[CIV_RIT]==hz);
            assert(c.dial.value[CIV_RIT_ON]==(hz!=0));
        }
    }
    uint8_t invalid[][3]={{0,0,1},{0x10,0xfb,1},{0,0xfa,1},{0xf0,0,0},{1,5,0},{0,0,2}};
    for(size_t i=0;i<sizeof invalid/sizeof *invalid;i++) {
        civ_t c={.pending=CIV_RIT,.deadline=250};
        uint8_t wire[]={0xfe,0xfe,0xe0,0x70,0x21,0,0,0,0,0xfd};
        memcpy(wire+6,invalid[i],3);
        civ_feed(&c,1,wire,sizeof wire);
        assert(c.pending==CIV_RIT && !c.dial.until[CIV_RIT]);
    }
    puts("PASS  551 verified G90S RIT offsets at every frame split including FE/FD, ambiguous requests refused");
}

static void check_g90s_replies(void)
{
    // Echo plus addressed response from the dev.5 probe on the G90S.
    const struct { uint8_t field, op, sub, a, b; size_t len; int value; } samples[] = {
        {CIV_AF,     0x14,0x01,0x00,0,1,0},
        {CIV_RF,     0x14,0x02,0x00,0,1,0},
        {CIV_WPM,    0x14,0x0c,0x56,0,1,56},
        {CIV_NBL,    0x14,0x12,0x02,0x55,2,255},
        {CIV_PITCH,  0x14,0x09,0x02,0x55,2,255},
        {CIV_SMETER, 0x15,0x02,0x07,0x01,2,107},
    };
    for (size_t i = 0; i < sizeof samples/sizeof *samples; ++i) {
        const uint8_t op=samples[i].op, sub=samples[i].sub, field=samples[i].field;
        uint8_t frame[]={0xfe,0xfe,0x70,0xe0,op,sub,0xfd,
                         0xfe,0xfe,0xe0,0x70,op,sub,samples[i].a,samples[i].b,0xfd};
        size_t n=14+samples[i].len;
        frame[n-1]=0xfd;
        for (size_t split=0; split<=n; split++) {
            civ_t c={.extended=true, .pending=field, .deadline=250};
            civ_feed(&c,40,frame,split);
            civ_feed(&c,80,frame+split,n-split);
            assert(!c.pending && c.dial.until[field]>80 && c.dial.value[field]==samples[i].value);
            assert(!c.timeouts && !c.rejects);
        }
    }
    civ_t c={.extended=true, .pending=CIV_SMETER, .deadline=250};
    uint8_t m[]={0xfe,0xfe,0xe0,0x70,0x15,2,0x07,1,0xfd};
    civ_feed(&c,30,m,sizeof m);
    assert(c.meter_low_first && c.meter_wire==0x0701);
    c.pending=CIV_SMETER;
    m[6]=2;
    civ_feed(&c,70,m,sizeof m);
    assert(c.dial.value[CIV_SMETER]==102);
    c.pending=CIV_SMETER;
    m[6]=1; m[7]=0x20;
    civ_feed(&c,100,m,sizeof m);
    assert(!c.meter_low_first && c.dial.value[CIV_SMETER]==120 && c.meter_replies==3);
    c.pending=CIV_SMETER;
    m[6]=0x56; m[7]=2;
    civ_feed(&c,110,m,sizeof m);
    m[6]=0xfa; m[7]=1;
    civ_feed(&c,120,m,sizeof m);
    assert(c.pending && c.meter_replies==3);
    uint8_t out[CIV_MAX];
    civ_next(&c,250,out);
    assert(c.timeouts==1 && !c.dial.until[CIV_SMETER]);
    c=(civ_t){.extended=true, .pending=CIV_RIT, .deadline=250};
    const uint8_t echo[]={0xfe,0xfe,0x70,0xe0,0x21,0,0xfd};
    civ_feed(&c,40,echo,sizeof echo);
    assert(c.pending==CIV_RIT && !c.dial.until[CIV_RIT]);
    civ_next(&c,250,out);
    assert(c.timeouts==1 && !c.dial.until[CIV_RIT]);
    puts("PASS  G90S compact BCD, meter byte order, split echo/reply, malformed frames and real timeouts");
}

static void level_reply(civ_t *cat, uint8_t field, uint8_t first, uint8_t second, int now)
{
    // The G90 omits the hundreds byte below 100.
    const uint8_t sub = field == CIV_AF ? 1 : field == CIV_RF ? 2 : 0x12;
    uint8_t body[] = {0xfe,0xfe,0xe0,0x70,0x14,sub,first,second,0xfd};
    cat->pending=field;
    cat->deadline=now+250;
    civ_feed(cat,now,body,second==0xfd ? 8 : 9);
    assert(!cat->pending);
}

static void check_levels(void)
{
    uint8_t wire[CIV_MAX];
    civ_t c={.extended=true,.dial={.freq_until=1500,.mode_until=1500}};
    level_reply(&c,CIV_RF,0,0xfd,10);
    level_reply(&c,CIV_NBL,2,0x55,15);
    assert(civ_level_unverified(&c.dial,CIV_RF) && civ_level_unverified(&c.dial,CIV_NBL));
    assert(!civ_tune(&c,20,CIV_RF,8) && !civ_tune(&c,20,CIV_NBL,230));
    assert(!c.timeouts && !c.rejects && c.dial.until[CIV_RF] > 20);
    // Genuine, non-placeholder readback unlocks only that field. A later
    // boundary level on the same live link is then meaningful.
    level_reply(&c,CIV_RF,1,0x27,25);
    assert(!civ_level_unverified(&c.dial,CIV_RF) && civ_level_unverified(&c.dial,CIV_NBL));
    level_reply(&c,CIV_RF,0,0xfd,30);
    assert(!civ_level_unverified(&c.dial,CIV_RF));
    level_reply(&c,CIV_NBL,1,0x27,35);
    level_reply(&c,CIV_NBL,2,0x55,40);
    assert(!civ_level_unverified(&c.dial,CIV_NBL));
    assert(civ_next(&c,1750,wire)>0);
    level_reply(&c,CIV_NBL,2,0x55,1800);
    level_reply(&c,CIV_RF,0,0xfd,1810);
    assert(civ_level_unverified(&c.dial,CIV_RF) && civ_level_unverified(&c.dial,CIV_NBL));

    // Recorded AF steps, an unchanged reply, and unrelated values.
    const struct {int before,target; uint8_t reply; bool ok;} cases[]={
        {0,8,0,false}, {0,13,9,true}, {9,26,0x18,true}, {18,32,0x27,true},
        {27,51,0x45,true}, {9,13,9,false}, {0,13,0x12,false}, {18,10,9,true},
        {0,10,0x10,true}, {9,0,0,true}, {0,10,0,false}
    };
    for (size_t i=0; i<sizeof cases/sizeof *cases; ++i) {
        c=(civ_t){.extended=true,.dial={.freq_until=1500,.mode_until=1500}};
        c.dial.until[CIV_AF]=12000;
        c.dial.value[CIV_AF]=cases[i].before;
        assert(civ_tune(&c,10,CIV_AF,cases[i].target));
        assert(civ_next(&c,11,wire)==9 && wire[4]==0x14 && wire[5]==1);
        civ_feed(&c,20,ack,sizeof ack);
        assert(c.result==TUNE_WAIT && civ_next(&c,21,wire)==7 && c.pending==CIV_AF);
        level_reply(&c,CIV_AF,cases[i].reply,0xfd,30);
        assert(c.result==(cases[i].ok?TUNE_OK:TUNE_FAILED));
        assert(c.returned==c.dial.value[CIV_AF]);
    }
    for (int i=0;i<=99;i++) {
        int value=i*255/99;
        assert(civ_step_level(CIV_RF,value,true)*99/255==(i<=96 ? i+3 : 99));
        assert(civ_step_level(CIV_RF,value,false)*99/255==(i>=3 ? i-3 : 0));
    }
    for (int n=10;n<=28;n+=18) {
        int field=n==10?CIV_NBL:CIV_AF;
        for (int i=0;i<=n;i++) {
            int value=i*255/n;
            int up=civ_step_level(field,value,true), down=civ_step_level(field,value,false);
            assert(up*n/255==(i<n ? i+1 : n));
            assert(down*n/255==(i>0 ? i-1 : 0));
        }
    }
    puts("PASS  recorded G90S AF steps, unchanged and wrong replies, RF / NB placeholders and link expiry");
}


// G90 revision 8 post-update capture. Preserve both the echo and addressed
// response. Split at every boundary, including the middle of the payload.
static void check_updated_levels(void)
{
    const struct { uint8_t field, op, sub, a, b; int decoded; } captured[] = {
        {CIV_SMETER,0x15,2,1,0x2a,122}, {CIV_RF,0x14,2,1,0x2e,126},
        {CIV_NBL,0x14,0x12,1,0x2f,127}, {CIV_PITCH,0x14,9,1,0x2f,127},
        {CIV_SMETER,0x15,2,1,0x1f,111}, {CIV_SMETER,0x15,2,1,0x28,120},
        {CIV_SMETER,0x15,2,1,0x13,115}, {CIV_SMETER,0x15,2,1,0x20,128},
        {CIV_WPM,0x14,0x0c,0,0x58,56}, {CIV_AF,0x14,1,0,0x12,18},
        {CIV_SMETER,0x15,2,1,0x2a,122}
    };
    uint8_t out[CIV_MAX];
    for (int split=0;split<=16;++split) {
        civ_t c={.extended=true,.dial={.freq_until=1500,.mode_until=1500}};
        for(size_t i=0;i<sizeof captured/sizeof *captured;++i) {
            uint8_t field=captured[i].field, op=captured[i].op, sub=captured[i].sub;
            uint8_t buf[]={0xfe,0xfe,0x70,0xe0,op,sub,0xfd,
                0xfe,0xfe,0xe0,0x70,op,sub,captured[i].a,captured[i].b,0xfd};
            c.pending=field;
            c.deadline=250;
            civ_feed(&c,10,buf,split);
            civ_feed(&c,20,buf+split,sizeof buf-split);
            assert(!c.pending && !c.timeouts && !c.rejects);
            if (!i) {
                assert(!c.mixed_levels && !c.dial.until[field]);
            } else {
                assert(c.mixed_levels && c.dial.until[field]>20);
                assert(c.dial.value[field]==captured[i].decoded);
            }
        }
        level_reply(&c,CIV_AF,0,9,28);
        assert(civ_tune(&c,30,CIV_AF,19));
        assert(civ_next(&c,31,out)==9 && out[6]==0 && out[7]==0x19);
        civ_feed(&c,32,ack,sizeof ack);
        assert(civ_next(&c,33,out)==7);
        level_reply(&c,CIV_AF,0,0x12,34);
        assert(c.result==TUNE_OK && c.returned==18);
        // The final radio test moved RF 50% -> 53% -> 50% and NB 5 -> 6 -> 5.
        // Requests use BCD. For NB level 6, reading 01 59 as BCD would give
        // 159 and incorrectly reject the successful request for 153.
        const struct { uint8_t field, sub, up, target, request, reply, actual; } steps[] = {
            {CIV_RF,  0x02, 1, 134, 0x34, 0x35, 133},
            {CIV_RF,  0x02, 0, 127, 0x27, 0x2e, 126},
            {CIV_NBL, 0x12, 1, 153, 0x53, 0x59, 153},
            {CIV_NBL, 0x12, 0, 128, 0x28, 0x2f, 127},
        };
        for (size_t i=0; i<sizeof steps/sizeof *steps; ++i) {
            int now=40+10*(int)i;
            uint8_t f=steps[i].field;
            int target=civ_step_level(f,c.dial.value[f],steps[i].up);
            assert(target==steps[i].target);
            assert(civ_tune(&c,now,f,target));
            assert(civ_next(&c,now+1,out)==9 && out[4]==0x14 && out[5]==steps[i].sub);
            assert(out[6]==1 && out[7]==steps[i].request);
            civ_feed(&c,now+2,ack,sizeof ack);
            assert(c.result==TUNE_WAIT && civ_next(&c,now+3,out)==7 && c.pending==f);
            level_reply(&c,f,1,steps[i].reply,now+4);
            assert(c.result==TUNE_OK && c.returned==steps[i].actual);
        }
        assert(civ_next(&c,1700,out)>0);
        assert(!c.mixed_levels && !c.mixed_hint && !c.dial.until[CIV_RF]);
    }

    // All 256 values have a unique inverse, even when the last nibble
    // looks decimal or wraps inside the decade.
    civ_t c={.extended=true,.mixed_levels=true};
    for (unsigned n=0;n<=255;n++) {
        level_reply(&c,CIV_RF,n/100,((n/10%10)<<4)|(n%16),20+n);
        assert(c.dial.value[CIV_RF]==(int)n);
    }
    c.pending=CIV_RF;
    c.deadline=800;
    uint8_t bad[]={0xfe,0xfe,0xe0,0x70,0x14,2,0,0x8a,0xfd};
    civ_feed(&c,500,bad,sizeof bad); // no value in 80..89 has low nibble A
    bad[6]=2; bad[7]=0x50;          // would be 256
    civ_feed(&c,501,bad,sizeof bad);
    bad[6]=1; bad[7]=0x2e; bad[5]=9; // different subcommand
    civ_feed(&c,502,bad,sizeof bad);
    assert(c.pending==CIV_RF);
    civ_next(&c,800,out);
    assert(c.timeouts==1);
    puts("PASS  updated G90S level frames, all split points, 256 values, BCD writes, true timeouts, stale format");
}

// Captured 26 00 foreground reply. Neither the voice alias nor a stale
// background VFO can satisfy a data-mode verification.
static void check_vfo_modes(void)
{
    uint8_t wire[CIV_MAX];
    const uint8_t query[]={0xfe,0xfe,0x70,0xe0,0x26,0,0xfd};
    const uint8_t reply[]={0xfe,0xfe,0xe0,0x70,0x26,0,1,1,1,0xfd};
    for (size_t split=0; split<=sizeof reply; split++) {
        civ_t c={.extended=true,.next=CIV_MODE,.dial={.freq_until=1500}};
        assert(civ_next(&c,1,wire)==sizeof query && !memcmp(wire,query,sizeof query));
        civ_feed(&c,2,query,sizeof query);
        assert(c.pending==CIV_MODE);
        civ_feed(&c,3,reply,split);
        civ_feed(&c,4,reply+split,sizeof reply-split);
        assert(c.dial.vfo_mode && c.dial.mode==CIV_UD && c.dial.filter==1 && c.mode_replies==1);
        assert(civ_tune(&c,5,CIV_MODE,CIV_LD));
        const uint8_t ld[]={0xfe,0xfe,0x70,0xe0,0x26,0,0,1,1,0xfd};
        assert(civ_next(&c,6,wire)==sizeof ld && !memcmp(wire,ld,sizeof ld));
        assert(civ_packet_valid(&c,wire,sizeof ld));
        wire[5]=1;
        assert(!civ_packet_valid(&c,wire,sizeof ld));
        civ_feed(&c,7,ack,sizeof ack);
        assert(civ_next(&c,8,wire)==sizeof query && !memcmp(wire,query,sizeof query));
        uint8_t res[]={0xfe,0xfe,0xe0,0x70,0x26,1,0,1,1,0xfd};
        civ_feed(&c,9,res,sizeof res);
        res[5]=0;res[6]=5;
        civ_feed(&c,10,res,sizeof res);
        res[6]=0;res[7]=2;
        civ_feed(&c,11,res,sizeof res);
        assert(c.pending && c.result==TUNE_WAIT);
        res[7]=0;
        civ_feed(&c,12,res,sizeof res);
        assert(c.result==TUNE_FAILED && c.dial.mode==0);
    }
    civ_t old={.extended=true,.next=CIV_MODE,.dial={.freq_until=1500}};
    assert(civ_next(&old,1,wire)==sizeof query);
    civ_feed(&old,2,nak,sizeof nak);
    old.next=CIV_MODE;
    assert(civ_next(&old,50,wire)==6 && wire[4]==4);
    uint8_t voice[]={0xfe,0xfe,0xe0,0x70,4,1,1,0xfd};
    civ_feed(&old,60,voice,sizeof voice);
    assert(!old.dial.vfo_mode && !civ_tune(&old,70,CIV_MODE,CIV_UD));
    assert(civ_tune(&old,71,CIV_MODE,5) && civ_next(&old,72,wire)==8 && wire[4]==6);
    puts("PASS  selected VFO data flag, split frames, mode verification, background rejection and legacy fallback");
}

static void check_filter_read_only(void)
{
    civ_t c = {.extended=true, .dial={.hz=7074000,.mode=CIV_UD,.filter=1,
               .vfo_mode=true,.freq_until=1500,.mode_until=1500}};
    const uint8_t query[]={0xfe,0xfe,0x70,0xe0,0x1a,3,0xfd};
    const uint8_t response[]={0xfe,0xfe,0xe0,0x70,0x1a,3,0x1a,0xfd};
    const uint8_t direct[]={0xfe,0xfe,0x70,0xe0,0x1a,3,0x28,0xfd};
    const uint8_t edges[]={0xfe,0xfe,0x70,0xe0,0x1a,5,0,0x10,3,9,0xfd};
    c.pending=CIV_IF_CODE;
    c.deadline=250;
    assert(civ_packet_valid(&c,query,sizeof query));
    assert(!civ_packet_valid(&c,direct,sizeof direct));
    assert(!civ_packet_valid(&c,edges,sizeof edges));
    civ_feed(&c,1,query,sizeof query);
    assert(c.pending==CIV_IF_CODE);
    civ_feed(&c,2,response,sizeof response);
    assert(!c.pending && c.dial.value[CIV_IF_CODE]==26 && c.dial.until[CIV_IF_CODE]>2);
    for (int i=0; i<=255; i++)
        assert(!civ_writable(CIV_IF_CODE,i) && !civ_tune(&c,3,CIV_IF_CODE,i));
    c.dial.mode_until=4;
    uint8_t out[CIV_MAX];
    civ_next(&c,5,out);
    assert(!c.dial.until[CIV_IF_CODE]);
    puts("PASS  G90S IF read, echo, stale mode and no direct or edge writes");
}

int main(void) { check_vfo_modes(); check_filter_read_only(); check_settings(); check_rit(); check_rit_digits(); check_g90s_replies(); check_levels(); check_updated_levels(); }
