"""Run in the IDF Python environment with a signed .g90 file as argument."""
from pathlib import Path
import sys
from cryptography.exceptions import InvalidSignature

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import g90_ota

data = Path(sys.argv[1]).read_bytes()
version = g90_ota.verify(data)
print("PASS  signed release", version)
for offset in (0, 8, 12, 44, 45, 127, 128, 128+48, 128+80, -33, -1, None):
    broken = bytearray(data)
    if offset is None:
        broken.pop()
    else:
        broken[offset] ^= 0x80
    try:
        g90_ota.verify(bytes(broken))
    except (InvalidSignature, ValueError):
        continue
    raise AssertionError(offset)
print("PASS  rejected changed metadata, signature, image header, payload and truncation")

# Capability comes from the running image. Neither the file being installed
# nor a version guess can override an older Tab5's TX-off requirement.
for capable in (False, True):
    for enabled in (False, True):
        for busy in (None, "radio_transmitting", "keyed_test_active", "digital_test_active", "test_active"):
            update = {"running": "v2.4.0-G90.19" if capable else "v2.4.0-G90.18", "ota": "idle"}
            if capable:
                update["ota_idle_tx"] = True
            tx = {"ready": enabled, "radio_transmitting": False}
            if busy:
                tx[busy] = True
            try:
                g90_ota.check_upload_status({"g90_port": True, "update": update, "tx_audio": tx})
                accepted = True
            except ValueError:
                accepted = False
            assert accepted == (not busy and (capable or not enabled))
print("PASS  uploader respects running firmware capability, radio TX and active test states")
