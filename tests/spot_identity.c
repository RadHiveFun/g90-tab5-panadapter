// Offline wire-format check. No sockets, operator configuration or live feeds.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "feat/self_spot_msg.h"
#include "g90_spot_identity.h"

typedef struct { char version[32]; } esp_app_desc_t;
static const esp_app_desc_t *description;
static const esp_app_desc_t *esp_app_get_description(void) { return description; }
static uint32_t s_seq, s_rand_id;
#include "spot_report.inc"

static void esp_http_client_set_header(const char *expected, const char *name, const char *value)
{
    assert(!strcmp(name,"User-Agent") && !strcmp(value,expected));
}

static void check_header(const char *client)
{
    #include "spot_agent.inc"
}

static unsigned u16(const uint8_t *p) { return 256u*p[0]+p[1]; }

static const uint8_t *field(const uint8_t *p, const char *expected)
{
    assert(*p==strlen(expected) && !memcmp(p+1,expected,*p));
    return p+1+*p;
}

static void check_version(const esp_app_desc_t *app, const char *version)
{
    description=app;
    char software[96], agent[160];
    snprintf(software,sizeof software,"RadHive G90 Panadapter %s",version);
    snprintf(agent,sizeof agent,"RadHive-G90-Panadapter/%s%s",version,G90_SPOT_CONTACT);
    check_header(agent);
    const spot_t spot={.call="N0CALL",.grid="AA00",.mode="FT8",.freq_hz=14075500,.snr_db=-5};
    for(int desc=0;desc<2;desc++) {
        uint8_t packet[DGRAM_MAX];
        int n=build_datagram(packet,&spot,1,desc,"N0TEST","AA00aa");
        assert(n>0 && n<=DGRAM_MAX && u16(packet)==10 && u16(packet+2)==(unsigned)n);
        const uint8_t *rx=packet+16+(desc ? sizeof DESC_RX+sizeof DESC_TX : 0);
        assert(u16(rx)==0x9992);
        const uint8_t *p=field(field(field(rx+4,"N0TEST"),"AA00aa"),software);
        const uint8_t *tx=rx+u16(rx+2);
        assert(tx>=p && tx-p<3 && u16(tx)==0x9993 && tx+u16(tx+2)==packet+n);
        while(p<tx) assert(*p++==0);
        p=field(tx+4,spot.call);
        assert(u16(p)*65536u+u16(p+2)==spot.freq_hz && (int8_t)p[4]==spot.snr_db);
        p=field(p+5,"FT8");
        assert(*p==1);
        field(p+1,spot.grid);
    }
}

int main(void)
{
    const esp_app_desc_t normal={"v2.5.1-G90.30"}, longest={"1234567890123456789012345678901"};
    check_version(&normal,normal.version);
    check_version(&longest,longest.version);
    check_version(&(esp_app_desc_t){""},"dev");
    check_version(NULL,"dev");
    assert(!strcmp(G90_SPOT_USER_AGENT,
        "RadHive-G90-Panadapter (+https://elekitsorparts.com/contact-us/ hamgearusa@gmail.com)"));
    char json[400];
    assert(self_spot_json(json,sizeof json,"n0test","us-1234",14075000,"FT8","Test"));
    assert(strstr(json,"\"source\":\"RadHive G90 Panadapter\"") &&
           strstr(json,"\"activator\":\"N0TEST\"") && strstr(json,"\"reference\":\"US-1234\""));
    puts("PASS  RadHive G90 Panadapter, PSK packets with/without templates, preserved station fields, "
         "spot contact headers, maximum and missing versions, POTA source");
}
