"""G90 regression based on the KX3 v2.5.1-r1 clock and user-label harness.

Run after building the G90 image. Use production callbacks and the compressed
web UI with deterministic time, hardware and browser stubs.
"""
import gzip
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

tree = Path(__file__).resolve().parents[1]
build = tree / "build-g90"
temp_root = build / "host"
temp_root.mkdir(exist_ok=True, parents=True)
os.environ.update(TMPDIR=str(temp_root), CLANG_MODULE_CACHE_PATH=str(temp_root/"modules"))

def function(src, signature):
    start = src.index(signature)
    opening = src.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (src[end] == '{') - (src[end] == '}')
        end += 1
    return src[start:end]

def unpack(blob):
    assert blob[:8] == b'QMXMAN\0\0'
    count = struct.unpack_from('<I', blob, 12)[0]
    pages = {}
    for i in range(count):
        at = 16 + 76 * i
        name = blob[at:at + 64].split(b'\0')[0].decode()
        off, size, expected = struct.unpack_from('<III', blob, at + 64)
        page = zlib.decompress(blob[off:off + size], -15)
        assert len(page) == expected
        pages[name] = page.decode()
    return pages


main = tree / 'main'
modal = (main / 'ui/ft8_time_modal.c').read_text()
server = (main / 'net/webserver.c').read_text()
cat = (main / 'cat/cat.h').read_text()
sync = (main / 'time_sync/time_sync.h').read_text()

# Compile the actual source selector, clock events and timer with deterministic
# UTC and LVGL stubs, replacing only widget construction and the radio/clock IO.
prelude = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include "kx3_port.h"
typedef struct { char text[160]; } lv_obj_t;
typedef int lv_event_t, lv_timer_t;
#define lv_label_set_text(obj,str) snprintf((obj)->text,sizeof((obj)->text),"%s",str)
#define lv_event_get_user_data(e) (*(e))
#define lv_obj_set_style_border_color(...) ((void)0)
#define lv_obj_set_style_border_width(...) ((void)0)
#define lv_obj_set_style_text_color(...) ((void)0)
#define lv_obj_add_flag(...) ((void)0)
#define lv_obj_clear_flag(...) ((void)0)
#define lv_obj_move_foreground(...) ((void)0)
#define lv_timer_pause(...) ((void)0)
#define lv_timer_resume(...) ((void)0)
#define date_confirm_modal_show() ((void)0)
#define LV_SYMBOL_EDIT ""
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_OK 0
static const time_t now_utc = 12*3600 + 34*60 + 17 + 1767225600;
#define time(p) now_utc
static int read_tv(struct timeval *v) {v->tv_sec=now_utc;v->tv_usec=100000;return 0;}
#define gettimeofday(p,z) read_tv(p)
static int queries, pushes, writes, corrections, h, m, sec;
static bool valid, ft4;
static int source=TIME_SOURCE_RTC;
static bool cat_is_ready(void) {return true;}
static int cat_query_qmx_time(int *a,int *b,int *c) {
    queries++; *a=6; *b=20; *c=19; return 0;
}
#define ft8_op_mode_name() (ft4 ? "FT4" : "FT8")
#define time_sync_get_effective_source() source
#define time_sync_get_source() source
#define time_sync_date_verified() true
#define time_sync_qmx_gps_confirmed() false
#define time_sync_get_ft8_offset_ms() 0
#define time_sync_mark_qmx() (source=TIME_SOURCE_QMX)
#define time_sync_mark_ft8() (source=TIME_SOURCE_FT8)
#define time_sync_push_to_qmx() (++pushes)
#define ft8_get_last_applied_ms(x) (*(x)=5)
static bool ft8_get_last_timing_ms(int *v) {if(valid)*v=250;return valid;}
static void time_sync_apply_correction_ms(int n) {assert(n==250);++corrections;}
static void time_sync_set_manual(int y,int month,int d,int hh,int mm,int s) {
    h=hh; m=mm; sec=s; ++writes; source=TIME_SOURCE_MANUAL;
}
"""
widgets = r"""
static void modal_build(void) {
    static lv_obj_t w[7];
    s_modal=w; s_hint_top=w+1; s_hint_ss=w+2; s_lbl_hh=w+3;
    s_lbl_mm=w+4; s_lbl_ss=w+5; s_lbl_date_row=w+6;
}
"""
checks = r"""
int main(void) {
    assert(!strcmp(WEB_ATTACHMENT("-log.txt"),"attachment; filename=g90-log.txt"));
    ft8_time_modal_show();
    assert(s_ss_mode==SS_SYNC_FT8 && s_hh_val==12 && s_mm_val==34);
    assert(KX3_PORT_RECEIVE_ONLY && !cat_has_radio_clock());
    for(int i=0;i<16;i++) {
        ss_tap_cb(NULL); timer_cb(NULL);
        assert(s_ss_mode==(i%2 ? SS_SYNC_FT8 : SS_SYNC_NTP));
        assert(!strstr(s_hint_ss->text,"QMX") && !strstr(s_hint_ss->text,"NTP"));
    }
    apply_cb(NULL); // no timing sample, do not rewrite the RTC
    assert(!s_open && !writes && !corrections);
    ft4=valid=true; source=TIME_SOURCE_SNTP;
    ft8_time_modal_show();
    assert(strstr(s_hint_ss->text,"FT4") && s_ss_display==16);
    ss_tap_cb(NULL);
    assert(strstr(s_hint_ss->text,"NTP") && s_ss_display==17);
    source=TIME_SOURCE_UNIT_GPS; timer_cb(NULL);
    assert(strstr(s_hint_top->text,"U-GPS") && !strstr(s_hint_ss->text,"NTP"));
    apply_cb(NULL);
    assert(!writes && !corrections);
    ft8_time_modal_show(); ss_tap_cb(NULL);
    hh_tap_cb(NULL); strcpy(s_edit_buf,"09"); check_cb(NULL);
    timer_cb(NULL); assert(s_hh_val==9 && s_ss_display==17);
    ss_tap_cb(NULL); timer_cb(NULL); assert(s_hh_val==9 && s_ss_display==17);
    ss_tap_cb(NULL); mm_tap_cb(NULL); strcpy(s_edit_buf,"66"); apply_cb(NULL);
    assert(s_open && !writes);
    strcpy(s_edit_buf,"23"); apply_cb(NULL);
    assert(!s_open && writes==1 && h==9 && m==23 && sec==17 && source==TIME_SOURCE_MANUAL);
    ft4=false; source=TIME_SOURCE_FT8;
    ft8_time_modal_show(); ss_tap_cb(NULL); ss_tap_cb(NULL); apply_cb(NULL);
    assert(corrections==1 && writes==1);
    ft8_time_modal_show(); ss_hold_cb(NULL); ss_release_cb(NULL); ss_tap_cb(NULL);
    assert(writes==2 && sec==0 && s_ss_mode==SS_SYNC_NTP);
    apply_cb(NULL); assert(corrections==1 && !queries && !pushes);
    ft8_time_modal_show(); cancel_cb(NULL); assert(!s_open && writes==2);
    puts("PASS  G90 FT8/FT4 clock, HH/MM edits, zero, GPS, NTP, Save and Cancel without CAT clock IO");
}
"""
with tempfile.TemporaryDirectory(dir=temp_root) as tmp:
    source = Path(tmp) / 'clock.c'
    source.write_text(
        '#include <time.h>\n' + sync[sync.index('typedef enum'):sync.index('} time_sync_source_t;') + len('} time_sync_source_t;')] +
        prelude + function(cat, 'static inline bool cat_has_radio_clock(') + '\n' +
        server[server.index('#if KX3_PORT_RECEIVE_ONLY', server.index('// Only the download name changes.')):server.index('static httpd_handle_t s_server')] +
        modal[modal.index('static const char *active_proto_label'):modal.index('static lv_obj_t *make_box')] +
        widgets + function(modal, 'void ft8_time_modal_show(') + checks)
    exe = Path(tmp) / 'clock'
    (Path(tmp) / 'sdkconfig.h').write_text("// No device settings needed for the clock.\n")
    subprocess.run([os.getenv('CC', 'cc'), '-std=gnu11', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', tmp, '-I', main,
                    source, '-o', exe], check=True)
    subprocess.run([exe], check=True)

for name in ('config', 'log', 'log-saved'):
    assert f'WEB_ATTACHMENT("-{name}.txt")' in server
assert '"inline; filename=" WEB_FILE_PREFIX "-shot-' in server
assert 'cat_has_radio_clock()' in (main / 'ft8_test.c').read_text()
assert 'cat_has_radio_clock()' in (main / 'ui/gps_status_view.c').read_text()

assert 'g90_release_label(' in server and '"running_label"' in server and '"target_label"' in server
assert '!strcmp(action, "gp_sync")' in server and '!strcmp(action, "gp_probe")' in server
app = (build/'tab5_g90_rx.bin').read_bytes()
assets = build / 'esp-idf/main'
packed = (assets / 'kx3_manual.bin').read_bytes()
gz = (assets / 'index.html.gz').read_bytes()
assert packed in app and gz in app
pages = unpack(packed)
assert not any('qmx' in page.lower() or 'KX3' in page for page in pages.values())
assert 'hold **SS**' in pages['kx3/network.md']
web = gzip.decompress(gz).decode()
for fmt in (b'g90-shot-', b'g90-log.txt', b'g90-config.txt', b'g90-log-saved.txt',
            b'G90 5W DIPOLE', b'G90 4W DOUBLET', b'G90 5W EFHW', b'Check G90 power and CAT',
            b'v%u.%u.%u-G90-r%u', b'/sdcard/qmx-panadapter/qso.adi'):
    assert fmt in app, fmt
for old in (b'arm: QMX', b'QMX source (tap)', b'filename=qmx-', b'QMX 5W', b'QMX+ 4W',
            b'QMX+ 5W', b'UTC(QMX)', b'QMX terminal is unavailable'):
    assert old not in app, old
assert 'const prefix = isKx3Port ? "g90" : "qmx"' in web
assert 'prefix + "-log-saved.txt"' in web and 'prefix + "-diag-"' in web
print('PASS  embedded manual, GPS guidance, diagnostic files, JS8 examples and original SD path')

def section(start, end):
    i = web.index(start)
    return web[i:web.index(end, i)]

# Use real handler bodies and product-dependent renderers. No network or device.
script = r"""
const assert = require("node:assert/strict");
const nodes={}, callbacks={};
let isKx3Port=false, saved, gps, src, lastRadio, pausedNow, grid;
const document={
    getElementById(id){return nodes[id]??={style:{},addEventListener(k,cb){callbacks[id+'-'+k]=cb}}},
    body:{appendChild(){}},createElement(tag){
        assert.equal(tag,'a');return {click(){saved=this.download},remove(){}};
    }
};
function gpsShowGrid(on){grid=on}
function gpsMsg(s){gps=s}
async function fetch(path){assert.equal(path,'/api/gps');return {json:async()=>({src})}}
function ssGrabPng(onReady){onReady('sample-url')}
function setTimeout(){}
""" + section('function productName()', 'let lastBandplan') + section(
    'function ssStamp()', 'document.addEventListener("keydown"') + section(
    'async function gpsPoll()', 'function gpsOpenModal()') + r"""
(async()=>{
    lastRadio="QMX"; src="none"; applyKx3PortUi(false);
    await gpsPoll(); assert.match(gps,/QMX/);
    callbacks['ss-save-click']({preventDefault(){}});assert.match(saved,/^qmx-shot-/);
    lastRadio="QDX"; await gpsPoll(); assert.doesNotMatch(gps,/QMX/);
    lastRadio="G90"; applyKx3PortUi(true); assert.equal(document.title,"G90 Panadapter");
    for(const id of ["term-btn","pause-btn","gpio-row","tune-ant-btn","sweep-btn"])
        assert.equal(nodes[id].style.display,"none");
    assert.equal(nodes['config-download-link'].download,"g90-config.txt");
    callbacks['ss-save-click']({preventDefault(){}});
    assert.match(saved,/^g90-shot-\d{8}-\d{6}\.png$/);
    for(src of ["none","qmx"]) {
        await gpsPoll(); assert.equal(grid,false);
        assert.match(gps,/Unit GPS/); assert.doesNotMatch(gps,/QMX/i);
    }
    const rx=settingFieldForProduct(["","rx_source","","","",[["qmx_usb","QMX / QDX"]]]);
    assert.equal(rx[5][0][0],"qmx_usb");assert.match(rx[5][0][1],/G90/);
    assert(kx3SettingHidden("", "qmx_rf_gain_db") && kx3SettingHidden("", "qmx_vol_db"));
    console.log("PASS  Browser G90 and fallback download names, GPS and input labels passed");
})().catch(err=>{console.error(err);process.exitCode=1});
"""
subprocess.run(["node", "-"], text=True, input=script, check=True)
