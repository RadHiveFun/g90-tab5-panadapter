"""Run the actual GitHub worker and OTA writer against two in-memory slots."""
import os
import platform
from pathlib import Path
import subprocess
import sys
import tempfile

src = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(src/"tools"))
import g90_ota

image = Path(sys.argv[1]).resolve()
package = image.read_bytes()
# Validate the entire fixture with the embedded public key. The harness admits
# only its exact verified envelope and descriptor at the signature boundary.
release = g90_ota.manifest(package)
assert image.name == release["version"] + ".g90"
def function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}", start)+2]

main = src / "main"
idf = Path(os.getenv("IDF_PATH", src.parents[2] / "toolchains/esp-idf-v5.5.5"))
cjson = idf / "components/json/cJSON"
task = (main / "net/update_check.c").read_text()
boot = (main / "net/ota_update.c").read_text()
modal = (main / "ui/ota_modal.c").read_text()
vt = (main / "ui/virtual_touch.c").read_text()
parts = [boot[boot.index("static const char *TAG"):boot.index("// Independent of the optional")],
         function(boot,"bool ota_radio_idle("), function(boot,"bool ota_update_restart_allowed("),
         boot[boot.index("void ota_clear_failure("):boot.index("static esp_err_t reject(")],
         boot[boot.index("static const char *transfer("):], task[task.index("#define CHECK_DELAY_US"):]]
parts += [r'''
typedef int lv_indev_t, lv_event_t;
#define LV_INDEV_TYPE_POINTER 1
#define LV_EVENT_PRESSED 1
#define LV_EVENT_CLICKED 2
#define lv_indev_active() (&fake_pointer)
#define lv_indev_get_type(p) LV_INDEV_TYPE_POINTER
#define lv_event_get_code(e) (*(e))
#define lv_tick_get() 1
static int fake_pointer;
static bool s_open;
static void refresh(void){}
typedef struct { int16_t x0, y0, x1, y1; } vt_finger_t;
''', modal[modal.index('typedef enum {'):modal.index("static void close_modal(")],
          function(modal,"static void ok_btn_cb("),
          vt[vt.index("#define VT_LIFT_US"):vt.index("static esp_err_t  (*s_hw_read)")],
          function(vt, "bool virtual_touch_start("), function(vt,"int virtual_touch_sample(")]
assert "virtual_touch_set_local_only(true)" in function(modal,"void ota_modal_show(")
assert "virtual_touch_set_local_only(false)" in function(modal,"static void close_modal(void)\n{")
assert "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" in (src/"sdkconfig").read_text()
web=(main/"net/webserver.c").read_text()
assert "g90_ota_install(" not in web and "g90_ota_download(" not in web
assert "ota_update_restart_allowed()" in web and "ota_update_reboot_pending()" in web
temp_root = src / "build-g90/host"
temp_root.mkdir(parents=True,exist_ok=True)
os.environ.update(TMPDIR=str(temp_root), CLANG_MODULE_CACHE_PATH=str(temp_root/"modules"))
with tempfile.TemporaryDirectory(dir=temp_root) as td:
    import json
    temp = Path(td)
    feed = temp/"latest.json"
    feed.write_text(json.dumps(release, indent=2)+"\n")
    (temp/"esp_http_server.h").write_text("// Mocked in ota_github.c\n")
    (temp/"esp_http_client.h").write_text("// Mocked in ota_github.c\n")
    (temp / "production.inc").write_text("\n".join(parts))
    exe = temp / "ota"
    flags = [] if platform.system()=="Darwin" else ["-lcrypto"]
    subprocess.run(["cc","-std=c11","-O1","-Wall","-fsanitize=address,undefined","-fno-sanitize-recover=all","-Wno-deprecated-declarations","-Wno-unused-variable",
                    "-I",main,"-I",main/"net","-I",cjson,"-I",temp,
                    src/"tests/ota_github.c",main/"net/g90_release.c",cjson/"cJSON.c",
                    "-o",exe,*flags],check=True)
    for slot in ("0","1"):
        subprocess.run([exe,feed,image,slot],check=True)
