"""Check the linked default receiver and type-check both optional P4 builds."""
from hashlib import sha256
import json
import os
import re
from pathlib import Path
import shlex
import subprocess

root = Path(__file__).resolve().parents[1]
build = root / "build-g90"
os.environ["TMPDIR"] = str(build / "tmp")
(build / "tmp").mkdir(exist_ok=True)
project = json.loads((build / "project_description.json").read_text())
image = (build / project["app_bin"]).read_bytes()
elf = build / project["app_elf"]
assert project["target"] == "esp32p4" and image[0] == 0xe9 and image[12:14] == b"\x12\x00"
assert image[32:36] == b"2T\xcd\xab"
assert image[48:80].rstrip(b"\x00").decode() == project["project_version"]
cmake = (root / "CMakeLists.txt").read_text()
upstream = re.search(r'set\(TAB5_UPSTREAM_VERSION "(v[0-9]+\.[0-9]+\.[0-9]+)"\)', cmake)[1]
revision = re.search(r'set\(G90_REVISION ([1-9][0-9]*)\)', cmake)[1]
assert project["project_version"] == f"{upstream}-G90.{revision}"
assert image[80:112].rstrip(b"\x00") == b"tab5_g90_rx"
assert image[144:176].startswith(b"v5.5.5")
assert image[176:208] == sha256(elf.read_bytes()).digest()
assert image[23] == 1 and image[-32:] == sha256(image[:-32]).digest()
print(project["project_name"], project["project_version"], project["target"], project["git_revision"])
print(project["app_bin"], len(image), "bytes")
print("SHA256", sha256(image).hexdigest())
print("ELF SHA256", image[176:208].hex())
print("PASS  app descriptor, ELF match and appended image digest")
for token in (b";agent=RadHive-G90-Panadapter", b"&prg=RadHive-G90-Panadapter",
              b"RadHive-G90-Panadapter.tq8", b"<PROGRAMID:22>RadHive G90 Panadapter"):
    assert token in image, token
print("PASS  QRZ and HamQTH identifiers, ADIF program name and LoTW filename")

commands = json.loads((build / "compile_commands.json").read_text())
units = {Path(e["file"]).relative_to(root / "main"): e for e in commands
         if Path(e["file"]).is_relative_to(root / "main")}
compiler = Path(shlex.split(units[Path("main.c")]["command"])[0])
nm = compiler.with_name("riscv32-esp-elf-nm")
symbols = {line.split()[-1] for line in subprocess.check_output([nm, "--defined-only", elf],
                                                              text=True).splitlines() if line.strip()}
required = set("""app_main g90_identify g90_select_iq cdc_acm_host_open_v2
    cdc_acm_host_send_custom_request cdc_acm_host_data_tx_blocking cdc_acm_host_set_control_line_state
    uac_host_device_start uac_host_device_read civ_feed civ_next audio_g90_push
    ui_init render_init render_waterfall_tick dsp_init ftx_decode_candidate cat_init
    ui_update_frequency cat_get_mode_str civ_tune receiver_tune civ_packet_valid g90_cw_process g90_cw_follow
    dsps_fird_f32_ansi dsps_fir_f32_ansi dsps_fft2r_fc32_ansi_""".split())
config = (build / "config/sdkconfig.h").read_text()
output = set("""stream_tx_pump stream_tx_xfer_done uac_host_device_write
    uac_host_device_tx_begin uac_host_device_tx_window uac_host_device_set_mute
    uac_host_device_set_volume_db uac_host_device_get_volume_db""".split())
tx = "#define CONFIG_G90_TX 1" in config
assert "#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1" in config
required.update("""esp_ota_begin esp_ota_write esp_ota_end esp_ota_abort esp_ota_set_boot_partition
    esp_ota_mark_app_valid_cancel_rollback ota_update_upload mbedtls_pk_verify
    update_check_start g90_release_parse g90_release_label g90_release_url g90_ota_download g90_ota_install
    virtual_touch_set_local_only ota_run_github""".split())
excluded = set("""ota_update_start
    try_open_qmx dsps_fird_f32_arp4 dsps_fir_f32_arp4 dsps_fft2r_fc32_arp4_""".split())
if tx:
    required.update(output | {"cat_kx3_tx_pcm_begin", "audio_tx_digital_run", "tx_band_guard_allows",
                              "audio_tx_write_frames", "cat_kx3_tx_bench_end",
                              "psk31_tx_iface", "psk31_tx_check_audio", "kx3_media_run",
                              "sstv_tx_send", "psk31_tx_send", "voice_tx_send", "ft8_tx_arm",
                              "rtty_tx_send", "wspr_tx_arm", "js8_ftx_start", "audio_tx_unavailable_reason"})
else:
    excluded.update(output)
required.update({"audio_modal_show_tab", "drawer_icon_input", "drawer_icon_audio",
                 "g_mode_art_ft8", "g_mode_art_sstv", "g_mode_art_wefax", "g_splash_img",
                 "js8_chat_copy", "dsp_ft8_capture_begin_seg", "g90_cw_process"})
excluded.update({"qdx_cw_tx_push", "qdx_usb_tx_play_segments", "qdx_usb_tx_play_fsk",
                 "cat_qdx_key_down", "kx3_ota_start", "kx3_release_check"})
assert not required - symbols, required - symbols
assert not symbols & excluded, symbols & excluded
print("PASS  RX and tuning, signed local and GitHub OTA with rollback support, legacy probes absent,",
      "operator PCM, media registration, SSTV, PSK/Olivia, voice and band guard present"
      if tx else "playback and unmute absent")
config = (build / "config/sdkconfig.h").read_text()
assert "#define CONFIG_G90_RADIO_CONTROL 1" in config and "#define CONFIG_G90_ACC_CHECK " not in config
# A saved zoom of 4 or starting local RX audio triggered a core 1 store
# fault in the optimized P4 FIR. Verify the binary above and fresh builds here.
defaults = (root / "sdkconfig.defaults").read_text().splitlines()
assert "CONFIG_G90_CAT_RIT=y" in defaults and "#define CONFIG_G90_CAT_RIT 1" in config
print("PASS  G90 RIT detection enabled in saved and default configurations")
assert "CONFIG_DSP_ANSI=y" in defaults and "#define CONFIG_DSP_ANSI 1" in config
assert "#define CONFIG_DSP_OPTIMIZED " not in config
assert "CONFIG_LWIP_MAX_SOCKETS=16" in defaults and "#define CONFIG_LWIP_MAX_SOCKETS 16" in config
print("PASS  portable FFT and FIR filters linked, P4 optimized FIR absent, 16 network sockets")
# Check both clean builds and the active configuration. A saved sdkconfig
# overrides sdkconfig.defaults and can bring back DMA allocation failures.
assert "CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y" in defaults
assert "#define CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC 1" in config
assert "#define CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC " not in config
for engine in ("AES", "GCM", "SHA"):
    option = "CONFIG_MBEDTLS_HARDWARE_" + engine
    assert f"# {option} is not set" in defaults
    assert f"#define {option} " not in config
for option in ("SPIRAM_MALLOC_ALWAYSINTERNAL=0", "HEAP_PLACE_FUNCTION_INTO_FLASH=y",
               "RINGBUF_PLACE_FUNCTIONS_INTO_FLASH=y", "RINGBUF_PLACE_ISR_FUNCTIONS_INTO_FLASH=y",
               "ESP_HOSTED_SDIO_OPTIMIZATION_RX_NONE=y"):
    assert "CONFIG_" + option in defaults, option
    name, value = option.split("=")
    assert f"#define CONFIG_{name} {1 if value == 'y' else value}\n" in config, option
print("PASS  Atlas mode artwork, drawer, JS8, segmented WSPR, PSRAM and Hosted SDIO configuration")
print("PASS  KX3 TLS settings, external RAM with software AES, GCM and SHA")
for flag in ("receive only", "passive", "ACC diagnostic"):
    overrides = build / "tmp/verify_options.h"
    overrides.write_text('#include "sdkconfig.h"\n#undef CONFIG_G90_TX\n' +
                         ('' if flag == 'receive only' else '#undef CONFIG_G90_RADIO_CONTROL\n') +
                         ('#define CONFIG_G90_ACC_CHECK 1\n' if flag == "ACC diagnostic" else ''))
    for name in ("main.c", "cat/civ.c", "usb/receiver.c", "cat/cat.c", "audio/audio.c", "audio/g90_tx.c",
                 "audio/kx3_media.c", "ui/audio_modal.c", "feat/sstv_tx.c", "feat/psk31_tx.c", "feat/voice_tx.c",
                 "ft8_tx.c", "wspr_tx.c", "rtty_tx.c", "net/webserver.c", "net/ota_update.c", "ui/ota_modal.c", "ui/kx3_settings_modal.c",
                 "ui/ui.c", "ui/ft8_screen_view.c", "ui/wspr_screen_view.c"):
        entry = units[Path(name)]
        args = shlex.split(entry["command"])
        args = args[:args.index("-o")] + ["-fsyntax-only", "-include", str(overrides), entry["file"]]
        subprocess.run(args, cwd=entry["directory"], check=True)
    print("PASS  P4 syntax", flag, "(off in the default image)")
