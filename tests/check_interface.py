"""Compare the common UI and input code with the two local, read-only references."""
import os
from pathlib import Path
import re
import subprocess

root = Path(__file__).resolve().parents[1]
kx3 = Path(os.getenv("TAB5_KX3", root.parents[1] / "Tab5/private"))
if not (kx3 / "CMakeLists.txt").is_file():
    raise SystemExit("Set TAB5_KX3 to a KX3 checkout with the matching upstream tag.")
tag = re.search(r'set\(TAB5_UPSTREAM_VERSION "(v[0-9]+\.[0-9]+\.[0-9]+)"\)',
                (root / "CMakeLists.txt").read_text())[1]
# KX3 appends a port revision to the upstream tag starting with v2.4.0-r1.
assert re.search(r'set\(PROJECT_VER "' + re.escape(tag) + r'(?:-r[1-9][0-9]*)?"\)',
                 (kx3 / "CMakeLists.txt").read_text()), "KX3 upstream version mismatch"
folders = ["main/" + d for d in ("ui", "display", "keyboard", "net/www", "render")]
inputs = ["main/" + d + "." + ext for d in ("hid_cursor", "hid_keycode", "hid_report_map",
          "bt_hid_mouse", "usb_hid_mouse", "util/hid_rotate") for ext in ("c", "h")]

def git(*args):
    return subprocess.check_output(["git", "--no-optional-locks", "-C", kx3, *args],
                                   text=True).splitlines()

def files(tree):
    paths = {p.relative_to(tree).as_posix() for d in folders for p in (tree/d).rglob("*")
             if p.is_file() and not p.name.startswith(".")}
    paths.update(p for p in inputs if (tree/p).is_file())
    return paths - {"main/net/www/FORGE-LICENSE.txt"}

upstream = set(git("ls-tree", "-r", "--name-only", tag, "--", *folders, *inputs))
old, new = files(kx3), files(root)
assert old and new == old, new ^ old
assert old == upstream | {"main/ui/kx3_settings_modal." + x for x in "ch"}, old ^ upstream
differences = git("diff", "--name-only", tag, "--", *folders, *inputs)
print("Upstream", tag, git("rev-parse", tag + "^{commit}")[0], len(upstream), "files")
print("KX3 working tree based on", git("rev-parse", "HEAD")[0], len(old), "files")
print("Existing upstream to KX3 differences", len(differences))
for path in differences:
    print(" ", path)
assert not set(differences).intersection(inputs)
assert not any(p.startswith("main/keyboard/") for p in differences)
assert set(inputs) <= upstream
allowed = {"main/" + p for p in [
    "ui/ui.c", "ui/ui.h", "ui/cw_screen_view.c", "ui/rtty_screen_view.c", "ui/ft8_screen_view.c", "ui/wspr_screen_view.c",
    "ui/kx3_settings_modal.c", "ui/kx3_settings_modal.h", "ui/ota_modal.c",
    "display/display.c", "render/render.c", "net/www/index.html"
]}
changed = {p for p in old if (root/p).read_bytes() != (kx3/p).read_bytes()}
# KX3 r3's native updater announces its own feed and reserves physical taps
# during its confirmation dialog. G90 keeps the upstream reader and touch code.
for path, marker in {"main/ui/reader_view.c": "KX3 %s available",
                     "main/ui/virtual_touch.c": "virtual_touch_set_local_only",
                     "main/ui/virtual_touch.h": "virtual_touch_set_local_only"}.items():
    if path in changed:
        assert marker in (kx3/path).read_text()
        assert (root/path).read_text().splitlines() == git("show", tag + ":" + path)
        allowed.add(path)
# The published KX3 r2 README adds a pointer to the bundled license.
# Keep the embedded Forge asset and every web control in the comparison.
notice = "main/net/www/FORGE-README.txt"
if notice in changed:
    assert (kx3 / notice).read_text().rstrip() == (root / notice).read_text().rstrip() + (
        "\n\nThe complete upstream v1.3.1 license is in FORGE-LICENSE.txt.")
    assert (root / "main/net/www/FORGE-LICENSE.txt").is_file()
    allowed.add(notice)
    print("KX3 Forge documentation adds a license reference")
print("KX3 to G90 differences", len(changed))
for path in sorted(changed):
    print(" ", path)
assert not changed - allowed, changed - allowed
print("PASS ", len(old - changed), "of", len(old), "G90 files identical to KX3 including the waterfall")
print("PASS  keyboard, HID key codes, cursor, rotation, USB and Bluetooth mouse sources identical across all three")

def shortcuts(source):
    return re.findall(r"k_kbd_(?:defaults|actions)\[\] = \{.*?\n\};", source, re.S)

path = "main/ui/ui.c"
bindings = shortcuts((kx3/path).read_text())
assert len(bindings) == 2
assert bindings == shortcuts((root/path).read_text())
assert bindings == shortcuts("\n".join(git("show", tag + ":" + path)))
print("PASS  shortcut action table and default assignments identical across all three")

# The G90 read-only BW exception removes exactly the KX3 preset popup, the
# label's click handler and its web equivalents. Keep the other checks strict.
def shared_controls(path, source):
    if path == "main/ui/ota_modal.c" and "virtual_touch_set_local_only" in source:
        pressed = "lv_obj_add_event_cb(s_ok_btn, ok_btn_cb, LV_EVENT_PRESSED, NULL);"
        assert source.count(pressed) == 1
        source = source.replace(pressed, "")
    if path == "main/ui/ui.c":
        start = source.index("static void bw_popup_open(void)\n{")
        stop = source.index("static void bw_label_clicked_cb(lv_event_t *e)\n{", start)
        assert all(cb in source[start:stop] for cb in ("bw_overlay_cb", "bw_preset_cb"))
        source = source[:start] + source[stop:]
        click = "lv_obj_add_event_cb(s_bw_label, bw_label_clicked_cb, LV_EVENT_CLICKED, NULL);"
        assert source.count(click) == 1
        source = source.replace(click, "")
    if path == "main/net/www/index.html":
        for item in ('id="dd-bw"', 'onclick="bwPillClick(event)"'):
            assert source.count(item) == 1
            source = source.replace(item, "")
    return source

def inventory(label, paths, pattern):
    count = 0
    for path in sorted(paths):
        def matches(tree):
            source = (tree / path).read_text(encoding="utf-8-sig")
            if tree == kx3:
                source = shared_controls(path, source)
            return [re.sub(r"\s+", " ", m.group()) for m in re.finditer(pattern,
                    source, re.S)]
        a, b = matches(kx3), matches(root)
        assert a == b, (label, path, set(a) ^ set(b))
        count += len(a)
    assert count > 0, label
    print("PASS ", count, label, "match KX3 in source order")

native = {p for p in old if p.endswith(".c")}
web = {"main/net/www/index.html"}
ui = (root/"main/ui/ui.c").read_text()
modal = (root/"main/ui/kx3_settings_modal.c").read_text()
page = (root/"main/net/www/index.html").read_text()
assert all(t not in ui for t in ("bw_popup", "bw_label_clicked_cb", "bw_preset_cb"))
assert all(t not in modal for t in ("ACT_BW_", "s_bw_value", "adjacent_bandwidth", '"Bandwidth"'))
assert all(t not in page for t in ("dd-bw", "set_bw", "buildBwDropdown", "bwPillClick"))
assert 's_bw_label, lv_color_hex(0xA8A8A8)' in ui and "radio.radio_bandwidth_hz" in ui
assert "s.g90_rx.bandwidth_hz" in page and "#pill-bw { color: #aaa;" in page
assert re.search(r"345,\s+165,\s+NULL,\s+bw_label_long_cb", ui)
assert "bwLongPressInit()" in page
print("G90 exception: read-only BW, no native or browser presets, no settings row")
assert modal.count('small_button(panel, "TX OFF", 635, 462, ACT_TX_TOGGLE)') == 1
assert "set_tx_enabled(!s_tx_display_on)" in modal
print("G90 exception: one operator-requested TX toggle beside TX level, using the shared button helper")
ota = (root/"main/ui/ota_modal.c").read_text()
assert "ota_update_restart_allowed()" in ota and "ota_update_start(" not in ota
assert 'xhr.open("POST", "/api/ota")' in page and 'picker.accept = ".g90"' in page
assert '"ota_install"' not in page and 'action: "ota_reboot"' in page
print("G90 updates use the existing web version label and the restart modal")
if "virtual_touch_set_local_only" in (kx3/"main/ui/ota_modal.c").read_text():
    print("KX3-specific OTA press check excluded from shared event count")
inventory("LVGL event registrations", native, r"\blv_obj_add_event_cb\s*\(.*?\)\s*;")
inventory("widget creation sites", native, r"\b(?:lv_\w+_create|mk_btn)\s*\(")
inventory("browser element IDs", web, r"""\bid=["'][^"']*["']""")
inventory("browser event listeners", web, r"\.addEventListener\s*\([^,]*,\s*[^\n]*")
inventory("browser inline handlers", web, r"""\bon\w+\s*=\s*(?:"[^"]*"|'[^']*')""")
print("Source comparison only. Preprocessor paths, pixels and live behavior require device checks.")
