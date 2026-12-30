"""Offline fixture replay. All generated files and compiler temporaries stay here."""
import json
import re
import os
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
os.chdir(root)
out = root / "build-g90/host"
out.mkdir(exist_ok=True, parents=True)
os.environ.update(TMPDIR=str(out), CLANG_MODULE_CACHE_PATH=str(out / "modules"))
acc = json.loads(Path("tests/fixtures/acc_ready.json").read_text())
freq, mode = json.loads(Path("tests/fixtures/cat-iq.json").read_text())["queries"]
with (out / "fixture.h").open("w") as f:
    print('static const char product[] = ' + json.dumps(acc['product']) + ';', file=f)
    wire = {k: v for k, v in acc.items() if k.endswith(('_setup', '_reply'))}
    for name, query in (("freq", freq), ("mode", mode)):
        for key in ["tx", "rx"]:
            wire[name + "_" + key] = query[key]
    for key, data in wire.items():
        values = ", ".join(map(str, bytes.fromhex(data)))
        print(f"static const uint8_t {key}[] = {{{values}}};", file=f)

cc = ["clang", "-std=gnu11", "-g", "-O1", "-fsanitize=address,undefined",
      "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", "-Imain/usb",
      "-Imain", "-Imain/audio", "-Imain/util", "-Imain/cat", "-Imain/dsp", "-Imain/render", "-Icomponents/ft8_lib", "-I" + str(out)]
def run(name, sources):
    subprocess.run(cc + sources + ["-o", str(out/name)], check=True)
    subprocess.run([out/name], check=True)

protocol = ["-Wall", "-Wextra", "-Werror", "tests/protocol.c", "main/usb/link.c", "main/cat/civ.c"]
run("protocol", protocol)
run("ota_manifest", ["-Wall", "-Wextra", "-Werror", "tests/ota_manifest.c"])
run("cw", ["tests/cw.c", "main/dsp/g90_cw.c"])
subprocess.run([sys.executable, "-B", "tests/rtty_tuning.py"], check=True)
run("settings", ["tests/controls.c", "main/cat/civ.c", "-DCONFIG_G90_RADIO_CONTROL=1", "-DCONFIG_G90_CAT_RIT=1"])
run("tuning", protocol + ["-DCONFIG_G90_RADIO_CONTROL=1"])

ft = Path("components/ft8_lib")
lib = [str(ft/"common/monitor.c")] + sorted(str(p) for d in ["fft", "ft8"] for p in (ft/d).glob("*.c"))
subprocess.run(["python3", "-B", "tests/test_uac2_clock.py"], check=True)

# The receiver mock supplies signatures and fake time, not substitute application code.
for header in ["sdkconfig", "settings", "esp_heap_caps", "freertos/ringbuf", "ui", "display",
               "esp_attr", "esp_log", "esp_timer", "esp_err", "freertos/FreeRTOS",
               "freertos/queue", "freertos/task", "usb/usb_host", "usb/usb_helpers",
               "usb/cdc_acm_host", "usb/uac_host"]:
    path = out / (header + ".h")
    path.parent.mkdir(exist_ok=True)
    path.write_text("")
receiver = ["tests/receiver.c", "main/usb/link.c", "main/cat/civ.c"]
run("cat_api", ["tests/cat_api.c", "main/cat/civ.c"])
run("cat_controls", ["tests/cat_api.c", "main/cat/civ.c", "-DCONFIG_G90_RADIO_CONTROL=1"])
# Exercise the real media registration and SSTV entry point without pulling
# in the unrelated PSK modulator, SD reader or LVGL tasks on the host.
psk = Path("main/feat/psk31_tx.c").read_text()
(out/"media_registration.inc").write_text(psk[psk.index("static atomic_uint s_endpoint;"):psk.index("static void lock(void)")])
sstv = Path("main/feat/sstv_tx.c").read_text()
(out/"sstv_send.inc").write_text(sstv[sstv.index("#define RATE_MAX"):])
presets = Path("main/feat/sstv_mode.c").read_text()
(out/"sstv_presets.inc").write_text(presets[presets.index("const uint32_t sstv_freqs"):presets.index("static const char *const FREQ_BAND")])
def function(file, signature):
    source = (root / "main" / file).read_text()
    start = source.index(signature + "\n{")
    return source[start:source.index("\n}", start)+2] + "\n"

# Atlas uses the same controls for all radios, with port-specific gain units.
drawer = Path("main/ui/ui.c").read_text()
(out/"atlas_controls.inc").write_text(
    "\n".join(re.findall(r"^#define DRAWER_SEC_\w+\s+\d+", drawer, re.M)) + "\n" +
    function("ui/ui.c", "static bool drawer_section_supported(int id)") +
    function("ui/audio_modal.c", "static void af_cb(lv_event_t *e)") +
    function("ui/audio_modal.c", "static void rf_cb(lv_event_t *e)"))
run("atlas_controls", ["tests/atlas_controls.c"])

# Exercise the shipping PSK packet builder and spot headers without sockets.
psk_report = Path("main/net/pskreporter.c").read_text()
feeds = Path("main/net/spots.c").read_text()
(out/"spot_report.inc").write_text(
    psk_report[psk_report.index("#define DGRAM_MAX"):psk_report.index("/* PSRAM")] +
    psk_report[psk_report.index("static void put_u16"):psk_report.index("static bool send_datagram")])
ua = feeds.index("    char ua[sizeof(G90_SPOT_PRODUCT")
(out/"spot_agent.inc").write_text(
    feeds[feeds.rindex("    const esp_app_desc_t *app", 0, ua):
          feeds.index("\n", feeds.index("esp_http_client_set_header(client, \"User-Agent\"", ua))])
for file in ("net/psk_rx.c", "net/wspr_self.c", "net/wsprnet.c", "feat/self_spot.c"):
    assert "G90_SPOT_USER_AGENT" in (root/"main"/file).read_text(), file
run("spot_identity", ["-Wall", "-Wextra", "-Werror", "tests/spot_identity.c", "main/feat/self_spot_msg.c"])

# Use the same request formatting and LoTW identification as the device.
def excerpt(name, start, end):
    body = (root/"main"/name).read_text()
    i = body.index(start)
    return body[i:body.index(end, i)]

(out/"qrz_agent.inc").write_text(
    excerpt("net/qrz_coords.c", "static const char QRZ_URL", "#define QRZ_RX_BUF_SIZE") +
    excerpt("net/qrz_coords.c", "    char url[sizeof QRZ_URL", "    if (!http_get"))
(out/"hamqth_agent.inc").write_text(
    excerpt("net/state_lookup.c", "        char url[160]", "        if (!http_get"))
(out/"lotw_ident.inc").write_text(
    excerpt("adif/lotw_upload.c", "        char ident[", "        // Tolerate a county"))
for file in ("net/state_lookup.c", "net/qrz_coords.c"):
    assert ".user_agent = G90_PRODUCT" in (root/"main"/file).read_text(), file
for file in ("adif/eqsl_upload.c", "adif/adif_log.c", "net/webserver.c"):
    assert "ROT_ARC_HEADER" in (root/"main"/file).read_text(), file
for file in ("net/webserver.c", "adif/lotw_upload.c"):
    assert "G90_TQ8_FILENAME" in (root/"main"/file).read_text(), file
page = (root/"main/net/www/index.html").read_text()
assert 'const program = "RadHive G90 Panadapter";' in page and 'PROGRAMID:" + program.length' in page
run("program_identity", ["tests/program_identity.c", "main/feat/wsjtx_msg.c", "main/adif/lotw_tq8.c"])

(out/"ota_idle.inc").write_text(
    Path("main/net/g90_ota_format.h").read_text().split("static bool g90_version")[0] +
    function("net/ota_update.c", "bool ota_radio_idle(void)") +
    function("net/ota_update.c", "bool ota_update_restart_allowed(void)") +
    function("net/ota_update.c", "static const char *transfer(ota_source_t *src, const esp_partition_t *slot)") +
    function("net/ota_update.c", "static esp_err_t upload_locked(httpd_req_t *req)") +
    function("net/ota_update.c", "esp_err_t ota_update_upload(httpd_req_t *req)"))
run("ota_idle", ["-Wall", "-Wextra", "-Werror", "tests/ota_idle.c"])

ui = Path("main/ui/ui.c").read_text()
(out/"tx_actions.inc").write_text(
    ui[ui.index("enum { G90_MODE_CHECKS"):ui.index("// The G90 CAT layer selects U-D")] +
    function("ui/ui.c", "bool ui_sync_digital_radio(uint32_t freq_hz)") +
    function("ui/kx3_settings_modal.c", "static int clamp_int(int value, int low, int high)") +
    function("ui/kx3_settings_modal.c", "static void set_tx_enabled(bool enable)") +
    function("ui/kx3_settings_modal.c", "static void step_tx_level(bool up)") +
    function("ui/ui.c", "static bool g90_page_uses_lower(uint32_t hz)") +
    function("ui/ui.c", "static void g90_decoder_mode(uint32_t hz)") +
    function("ui/ui.c", "static void g90_page_mode_tick(void)") +
    function("ft8_tx.c", "static uint32_t ftx_span_hz(ftx_protocol_t p)") +
    function("ft8_tx.c", "bool ft8_tx_arm(const ft8_tx_request_t *req, char *out_err, size_t out_err_len)") +
    function("ft8_tx.c", "void ft8_tx_disarm(void)") +
    function("ui/ft8_screen_view.c", "static void start_cq_run(bool interactive)") +
    function("ui/ft8_screen_view.c", "static void cq_btn_cb(lv_event_t *e)"))
run("tx", ["tests/tx.c", "main/usb/link.c", "main/audio/kx3_tx_pcm.c", *lib,
           "main/util/bandplan.c", "main/util/maidenhead.c",
           "main/audio/kx3_rtty_pcm.c", "main/feat/psk31_tx_core.c", "main/feat/olivia.c",
           "main/feat/sstv_enc.c", "main/feat/sstv.c", "-DCONFIG_G90_RADIO_CONTROL=1", "-DCONFIG_G90_TX=1"])
run("receiver", receiver)
run("extended", receiver + ["-DCONFIG_G90_RADIO_CONTROL=1"])
run("extended_rit", receiver + ["-DCONFIG_G90_RADIO_CONTROL=1", "-DCONFIG_G90_CAT_RIT=1"])
run("acc", receiver + ["-DCONFIG_G90_ACC_CHECK=1"])

# Use the original application's decimation coefficients in the host FIR.
source = Path("main/dsp/dsp.c").read_text()
start = source.index("static const float s_ft8_lpf_taps")
(out/"filter.h").write_text(source[start:source.index("};", start)+2])
run("signal", ["tests/signal.c", "main/util/pan_view.c", *lib])

# Replay the same PSRAM allocation, pre-ring drain and padding used on Tab5.
wspr = Path("main/wspr_rx.c").read_text()
def declarations(text, first, last):
    start = text.index(first)
    return text[start:text.index("\n", text.index(last, start)) + 1]

(out/"wspr_capture.inc").write_text(
    declarations(source, "#define FT8_PRE_CAP", "s_cap_begin_head") +
    declarations(source, "static float *s_ft8_dst", "s_ft8_active") +
    source[source.index("static void ft8_dst_put"):source.index("esp_err_t dsp_ft8_capture(float")] +
    declarations(wspr, "#define CAP_SAMPLES", "#define CAP_AT") +
    declarations(wspr, "#define WSPR_PCM_SLOTS", "#define WSPR_PCM_SLOTS") +
    declarations(wspr, "static int16_t      *s_pcm", "s_cap[CAP_SEGS]") +
    function("wspr_rx.c", "static bool rx_buffers_alloc(void)") +
    function("wspr_rx.c", "static void cap_free(void)"))
run("wspr_capture", ["tests/wspr_capture.c", "main/wspr_proto.c", "main/wspr_fano.c",
                    "main/wspr_subtract.c", *sorted(str(p) for p in (ft/"fft").glob("*.c"))])
