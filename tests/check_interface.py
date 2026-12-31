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

# Compare working files directly to the tag. A local integration may have
# new untracked assets that "git diff <tag>" reports as deleted.
blobs = {}
for line in git("ls-tree", "-r", tag, "--", *folders, *inputs):
    meta, name = line.split("\t", 1)
    blobs[name] = meta.split()[2]
upstream = set(blobs)
old, new = files(kx3), files(root)
assert old and new == old, new ^ old
assert old == upstream | {"main/ui/kx3_settings_modal." + x for x in "ch"}, old ^ upstream
def same_as_upstream(tree):
    paths = sorted(upstream)
    ids = subprocess.check_output(["git", "hash-object", "--no-filters", "--stdin-paths"],
            input="\n".join(paths)+"\n", text=True, cwd=tree).splitlines()
    assert len(ids) == len(paths)
    return {name for name, oid in zip(paths, ids) if blobs[name] == oid}

shared = same_as_upstream(kx3)
differences = sorted(upstream - shared)
print("Upstream", tag, git("rev-parse", tag + "^{commit}")[0], len(upstream), "files")
print("KX3 working tree based on", git("rev-parse", "HEAD")[0], len(old), "files")
print("Byte-identical across all three", len(shared & same_as_upstream(root)))
print("KX3-only paths", sorted(old - upstream))
print("Existing upstream to KX3 differences", len(differences))
for path in differences:
    print(" ", path)
assert not set(differences).intersection(inputs)
assert not any(p.startswith("main/keyboard/") for p in differences)
assert set(inputs) <= upstream
allowed = {"main/" + p for p in [
    "ui/help_topics.c", "ui/band_hop_picker.c", "ui/audio_modal.c", "ui/ui.c", "ui/ui.h", "ui/cw_screen_view.c", "ui/rtty_screen_view.c", "ui/ft8_screen_view.c", "ui/wspr_screen_view.c",
    "ui/kx3_settings_modal.c", "ui/kx3_settings_modal.h", "ui/ota_modal.c",
    "display/display.c", "render/render.c", "net/www/index.html"
]}
changed = {p for p in old if (root/p).read_bytes() != (kx3/p).read_bytes()}
# Same reader banner and virtual touch gate as KX3. G90 tags can be longer.
reader = "main/ui/reader_view.c"
assert (root/reader).read_text() == (kx3/reader).read_text().replace(
    "kx3_release", "g90_release").replace("ver[24]", "ver[32]")
allowed.add(reader)
# The published KX3 r2 README adds a pointer to the bundled license.
# Keep the embedded Forge asset and every web control in the comparison.
notice = "main/net/www/FORGE-README.txt"
if notice in changed:
    assert (kx3 / notice).read_text().rstrip() == (root / notice).read_text().rstrip() + (
        "\n\nThe complete upstream v1.3.1 license is in FORGE-LICENSE.txt.")
    assert (root / "main/net/www/FORGE-LICENSE.txt").is_file()
    allowed.add(notice)
    print("KX3 Forge documentation adds a license reference")
# Only the radio names differ in the help headings and CAT wait prompt.
for filename in ("main/ui/help_topics.c", "main/ui/band_hop_picker.c"):
    assert (kx3/filename).read_text().replace("KX3 settings", "G90 settings").replace(
        '"KX3 CW"', '"G90 CW"').replace("the KX3 CAT bridge", "the G90 CAT bridge") == (root/filename).read_text()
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
assert all(x in ota for x in ("virtual_touch_set_local_only(true)", "g90_ota_download(pressed_version",
                               "g90_ota_install(pressed_version", "Download now", "Install & restart"))
assert "ota_github" in page and "install on Tab5" in page
assert 'snprintf(shown_version, sizeof(shown_version), "%s", latest)' in ota
assert "g90_release_label(latest, offer_label" in ota and "g90_release_label(running, current_label" in ota
assert '"Update %s", offer_label' in ota and ota.count('"%s verified", offer_label') == 2
assert "checkPageIsStale(u.running)" in page and "u.running_label" in page and "u.target_label" in page
assert not changed.intersection({"main/ui/ft8_time_modal.c", "main/ui/gps_status_view.c"})
print("PASS  KX3 FT8/FT4 clock and GPS code, separate labels and OTA confirmation IDs")
print("PASS  native GitHub confirmations, physical press check and signed local update control")
inventory("LVGL event registrations", native, r"\blv_obj_add_event_cb\s*\(.*?\)\s*;")
inventory("widget creation sites", native, r"\b(?:lv_\w+_create|mk_btn)\s*\(")
inventory("browser element IDs", web, r"""\bid=["'][^"']*["']""")
inventory("browser event listeners", web, r"\.addEventListener\s*\([^,]*,\s*[^\n]*")
inventory("browser inline handlers", web, r"""\bon\w+\s*=\s*(?:"[^"]*"|'[^']*')""")
# The v2.5.1 picker has a single native and browser destination per mode.
def section(text, start, stop):
    i = text.index(start)
    return text[i:text.index(stop, i+len(start))]

def board(text):
    return section(text, "static const ld_mode_t LD_MODES", "\n};")

reference = (kx3/"main/ui/ui.c").read_text()
assert board(ui) == board(reference) == board("\n".join(git("show", tag + ":main/ui/ui.c")))
# Keep WSPR visible even on a diagnostic G90 built without playback.
assert "#define TAB5_WSPR_CONTROLS 1" in (root/"main/kx3_port.h").read_text()
assert "#define KX3_PORT_WSPR_TX_ENABLED KX3_PORT_RECEIVE_ONLY" in (kx3/"main/kx3_port.h").read_text()
assert "#define KX3_PORT_RECEIVE_ONLY 1" in (kx3/"main/kx3_port.h").read_text()
for start, stop in (("static bool ld_mode_offered(int m)", "\nstatic void left_drawer_open(void)"),
                    ("static bool drawer_section_supported(int id)", "\n}")):
    assert section(ui, start, stop).replace('"G90 Panadapter"', '"KX3 Panadapter"').replace(
        "#if !TAB5_WSPR_CONTROLS", "#if !KX3_PORT_WSPR_TX_ENABLED") == section(reference, start, stop)
destinations = re.findall(r"\[LD_M_(\w+)\].*?LD_DEST\(([^)]+)\)", board(ui))
web_board = next(line for line in page.splitlines() if 'id="mode-board"' in line)
screens = re.findall(r'data-screen="([^"]+)"', web_board)
assert len(destinations) == len(set(screens)) == len(screens) == 12
assert screens == ["panadapter" if name == "PAN" else name.lower() for name, route in destinations]
server = (root/"main/net/webserver.c").read_text()
assert all(f'!strcmp(scr, "{name}")' in server for name in screens)
for path, start, stop in (("main/net/www/index.html", "function modeBoardOpen()", "/* TXCQ slot parity"),
                         ("main/net/webserver.c", '} else if (action && strcmp(action, "set_screen")', '} else if (action &&')):
    assert section((root/path).read_text(), start, stop) == section((kx3/path).read_text(), start, stop)
assert '"ota_autodl"' in section(page, "const KX3_HIDDEN_SETTINGS", "function kx3SettingHidden")
assert "kx3_settings_modal_show();" in section(ui, "static void smeter_tap_cb(lv_event_t *e)", "\n}")
assert "s_bp_tap_guarded" in ui and "update_line_hit((int)p.x)" in ui
audio = (root/"main/ui/audio_modal.c").read_text()
for marker in ("G90 sound-card adapter (USB)", "cat_g90_set_rf_gain_raw(raw)", "cat_kx3_set_af_gain_raw(raw)",
               "k.rf_gain_raw != CAT_KX3_UNKNOWN", "k.af_gain_raw != CAT_KX3_UNKNOWN"):
    assert marker in audio
print("PASS  12 mode routes, picker rendering, drawer support, audio bindings and radio settings entry")
def browser_functions(source):
    return set(re.findall(r"^(?:async )?function (\w+)\(", source, re.M))

peer = browser_functions((kx3/"main/net/www/index.html").read_text())
ours = browser_functions(page)
assert peer - ours == {"buildBwDropdown", "bwPillClick", "forceUpdateCheck"}
assert not ours - peer
print("PASS ", len(ours), "named browser functions shared with KX3 after BW and OTA exceptions")
print("Source comparison only. Preprocessor paths, pixels and live behavior require device checks.")
