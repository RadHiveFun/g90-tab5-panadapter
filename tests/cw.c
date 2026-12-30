#include "g90_cw.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static g90_cw_t decoder, image;
static char text[32];
static unsigned position, samples;
static uint32_t seed = 3;
static float noise(void)
{
    seed = seed*1664525u + 1013904223u;
    return ((int)(seed >> 16) - 32768) / 256.f;
}

static void tone(int hz, int n)
{
    for (int k=0; k<n; ++k) {
        double phase = hz * 6.28318530718 * samples++ / 48000.;
        float i = noise(), q = noise();
        if (hz) { i += 500*cos(phase); q += 500*sin(phase); }
        char c = g90_cw_pair(&decoder, i, q);
        if (c) {
            assert(position < sizeof(text)-1);
            text[position++] = c;
        }
        assert(!g90_cw_pair(&image, i, q));
    }
}

int main(void)
{
    for (int hz=-700; hz<=700; hz+=1400) {
        for (int speed=14; speed<=26; speed+=6) {
            int dot = 57600 / speed;
            position = 0;
            g90_cw_reset(&decoder, hz);
            g90_cw_reset(&image, -hz);
            tone(0, 48000);
            for (const char *p="... --- ...  -.-. --.-"; *p; p++) {
                if (*p==' ') tone(0, p[-1]==' ' ? 4*dot : 2*dot);
                else {
                    tone(hz, *p=='.' ? dot : 3*dot);
                    tone(0, dot);
                }
            }
            tone(0, 48000);
            text[position] = 0;
            assert(!strcmp(text, "SOS CQ "));
        }
    }
    puts("PASS  local CW and CW-R, noisy SOS CQ at 14/20/26 WPM, opposite sideband rejected");
}
