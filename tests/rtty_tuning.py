"""Compare spot and waterfall tuning with a fake dial, no radio and no transmitter."""
import os
from pathlib import Path
import re
import subprocess
import sys

g = Path(__file__).resolve().parents[1]
tmp = g / "build-g90/host/paired"
tmp.mkdir(exist_ok=True, parents=True)
os.environ.update(TMPDIR=str(tmp), CLANG_MODULE_CACHE_PATH=str(tmp / "modules"))

trees = [("G90", g)]
if "--compare-kx3" in sys.argv:
    trees.insert(0, ("KX3", Path(os.getenv("TAB5_KX3", g.parents[1] / "Tab5/private"))))
for label, tree in trees:
    def code(path): return (tree / "main" / path).read_text()
    def function(path, signature):
        s=code(path)
        start=s.index(signature)
        return s[start:s.index("\n}",start)+2]+"\n"

    view="ui/rtty_screen_view.c"
    src = r"""
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include "rtty_rx.h"
#define ESP_OK 0
#define KX3_PORT_RECEIVE_ONLY 1
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
enum { RTTY_VAR_RTTY, RTTY_VAR_SSTV, RTTY_VAR_NAVTEX };
static int s_var=RTTY_VAR_RTTY;
static rtty_rx_cfg_t cfg;
static uint32_t dial;
static bool rtty_tx_keyed(void) {return false;}
static bool cat_kx3_rx_blocked_by_tx(void) {return false;}
static uint32_t cat_get_frequency(void){return dial;}
static void ui_update_frequency(uint32_t hz){}
static int cat_set_frequency_forced(uint32_t hz){dial=hz;return ESP_OK;}
static void rtty_rx_get_cfg_mock(rtty_rx_cfg_t *c){*c=cfg;}
static void rtty_rx_apply_mock(const rtty_rx_cfg_t *c){cfg=*c;}
#define rtty_rx_get_cfg rtty_rx_get_cfg_mock
#define rtty_rx_apply rtty_rx_apply_mock
"""
    for path,fields in [("ui/rtty_screen_view.h",("RTTY_TAP_AUDIO_HZ","RTTY_TUNE_MIN_HZ")),
                        ("rtty_tx.h",("RTTY_TX_AUDIO_LO","RTTY_TX_AUDIO_HI","RTTY_TX_QSY_CENTRE"))]:
        for field in fields:
            src += re.search(r"^#define "+field+r"\s+\d+",code(path),re.M)[0]+"\n"
    src+=re.search(r"uint32_t cat_quantise_dial_hz\([^)]*\)\s*\{[^}]+\}",code("cat/cat.c"))[0]+"\n"
    for path,fn in [(view,"static const char *tune_centre_hz("),
                    (view,"const char *rtty_screen_view_tune_mark_hz("),
                    (view,"const char *rtty_screen_view_tap_hz("),
                    ("rtty_log.c","uint32_t rtty_log_rf_hz("),
                    ("rtty_tx.c","static uint32_t qsy_target(")]:
        src+=function(path,fn)
    tx=code("rtty_tx.c")
    gate=tx[tx.index("bool need_qsy ="):tx.index(";",tx.index("bool need_qsy ="))+1]
    src+=r"""
int main(void) {
    uint32_t mark=14085000;
    int shift=170;
    for (int rev=0;rev<=1;rev++) for (int spot=0;spot<=1;spot++) {
        dial=14085915;
        cfg=(rtty_rx_cfg_t){.reverse=rev,.mark_pitch_hz=KX3_RTTY_DEFAULT_PITCH,.shift_hz=shift};
        const char *err=spot?rtty_screen_view_tune_mark_hz(mark):
              rtty_screen_view_tap_hz(dial-1000);
        assert(!err);
        int centre=cfg.offset_hz;
        float audio_centre=kx3_rtty_audio_hz(cfg.mark_pitch_hz,centre);
        GATE
        uint32_t logged=rtty_log_rf_hz(dial,&(rtty_rx_status_t){.cfg=cfg},false);
        printf("%-10s rev=%d  dial=%u  offset=%d  audio centre=%.0f  logged MARK=%u  TX dial change=%s",
            spot?"Spot":"Waterfall",rev,dial,centre,audio_centre,logged,need_qsy?"yes":"no");
        if(need_qsy) printf(" to %u",qsy_target(dial,centre,cfg.mark_pitch_hz));
        puts("");
        if(spot) {
            assert(logged==mark && !need_qsy);
            assert(dial==mark+DIAL_ADJ);
            assert(audio_centre==cfg.mark_pitch_hz+(rev?-85:85));
        } else assert(dial==14085915 && centre==-1000);
    }
    int pitches[]={915,1275,1445,2125}, shifts[]={170,200,425,450,850};
    for (int p=0;p<4;p++) for(int i=0;i<5;i++) for(int rev=0;rev<2;rev++){
        dial=14230000;
        cfg=(rtty_rx_cfg_t){.reverse=rev,.mark_pitch_hz=pitches[p],.shift_hz=shifts[i]};
        assert(!rtty_screen_view_tune_mark_hz(mark));
        assert(dial==mark+DIAL_ADJ);
        int delta=(rev?-1:1)*(int)lroundf(shifts[i]*0.5f);
        assert(kx3_rtty_audio_hz(cfg.mark_pitch_hz,cfg.offset_hz)==pitches[p]+delta);
        assert(rtty_log_rf_hz(dial,&(rtty_rx_status_t){.cfg=cfg},false)==mark);
    }
    puts("PASS  40 MARK spots across 4 pitches, 5 shifts and both polarities");
}
""".replace("GATE",gate).replace("DIAL_ADJ","cfg.mark_pitch_hz" if label=="G90" else "0")
    path=tmp/("mark-"+label+".c")
    path.write_text(src)
    subprocess.run(["clang","-std=gnu11","-O1","-fsanitize=address,undefined","-fno-sanitize-recover=all","-I"+str(tree/"main"),path,"-lm","-o",tmp/("mark-"+label)],check=True,cwd=tmp)
    print(label,"with MARK pitch 915 Hz and shift 170 Hz, no AFC, fake CAT")
    print(subprocess.check_output([tmp/("mark-"+label)],text=True,cwd=tmp),end="")
