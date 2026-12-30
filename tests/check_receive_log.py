"""Verify a continuous Tab5 boot and five steady minutes of G90 receive diagnostics."""
from pathlib import Path
import re
import sys

log = Path(sys.argv[1]).read_text(errors="replace")
log = re.sub(r"\x1b\[[0-9;]*m", "", log)
errors = []


def check(condition, description):
    print("PASS" if condition else "FAIL", description)
    if not condition:
        errors.append(description)


def rows(pattern):
    return [tuple(map(int, m)) for m in re.findall(pattern, log)]


boots = re.findall(r"app_init: App version:\s+(\S+)", log)
check(len(boots) == 1 and not re.search(r"Guru Meditation|Rebooting|panic_hook:", log),
      f"one boot without a panic or restart, versions {boots}")
check("Task watchdog got triggered" not in log, "no task watchdog warnings")
check("FD e2e selftest: PASS" in log and "sim synth selftest: PASS" in log,
      "both CPU-intensive startup FT8 tests passed")
check(log.count("g90: capture ready") == 1, "one capture session")
usb = rows(r"\((\d+)\) uac-host: RX xport: \d+ xfers \d+ B (\d+) badpkt")
bad = sum(n for _, n in usb)
check(len(usb) >= 31 and usb[0][0] < 20000
      and all(0 < b[0]-a[0] < 12000 for a, b in zip(usb, usb[1:])),
      f"at least 31 continuous USB reports from startup, observed {len(usb)}")
check(usb and not bad and "Malformed stereo packet" not in log,
      f"{bad} bad USB packets including startup")
host = rows(r"g90: host (\d+) pairs in (\d+) ms, (\d+) pairs/s")
check(len(host) >= 2 and all(0 < b[1]-a[1] < 12000 and b[0] > a[0]
                            for a, b in zip(host, host[1:])), "continuous host counters")
if len(host) >= 2:
    pairs = host[-1][0] - host[0][0]
    ms = host[-1][1] - host[0][1]
    rate = 1000 * pairs / ms if ms > 0 else 0
    check(ms >= 300000 and abs(rate - 48000) <= 48,
          f"{pairs} pairs over {ms} ms after first report, {rate:.3f} pairs/s")
rx = rows(r"g90: RX pairs=\d+ bytes=\d+ zero=(\d+) concealed=(\d+) drops=(\d+) "
          r"short=(\d+) clips=(\d+) CAT overflows=(\d+) full=(\d+) framing=(\d+) "
          r"coding=(\d+) TX packets=(\d+) malformed=(\d+)")
# The adapter can outlive a Tab5 flash. Its RX counters span USB sessions.
# Show the initial value separately and reject any change, including a reset.
if rx:
    print(f"Adapter FIFO dropped bytes at first and last reports {rx[0][2]} -> {rx[-1][2]}")
    if rx[0][2]:
        print("NOTE prior FIFO drops present, their timing before report 1 is unknown")
check(rx and len(rx) == len(host) and all(row[2] == rx[0][2] for row in rx)
      and all(not any(row[:2]+row[3:]) for row in rx),
      f"no new FIFO drops, zero other adapter errors and TX packets across {len(rx)} reports")
keys = rows(r"g90: .*? PTT=(\d+)/(\d+) CW=(\d+)/(\d+)")
check(keys and not any(map(any, keys)), "zero PTT and CW transitions")
cat = rows(r"\((\d+)\) g90: CAT dial=\d+ Hz mode=\S+ filter=\w+ replies 03=(\d+) (?:04|mode)=(\d+) "
           r"timeouts=(\d+) rejected=(\d+)")
if cat:
    print("Last CAT report", re.findall(r"g90: CAT dial=.*", log)[-1].strip())
check(cat and len(cat) >= len(host) and not any(t or r for _, _, _, t, r in cat)
      and "g90: CAT timeout" not in log, "zero CAT timeouts and rejections")
for op, i in (("03", 1), ("mode", 2)):
    updates = [row[0] for index, row in enumerate(cat)
               if row[i] and (not index or row[i] > cat[index-1][i])]
    check(len(updates) >= 2 and all(b[i] >= a[i] for a, b in zip(cat, cat[1:]))
          and all(b-a < 12000 for a, b in zip(updates, updates[1:]))
          and cat[-1][0] - updates[-1] < 12000,
          f"periodic CAT {op} progress throughout capture")
meter = rows(r"g90: CAT meter replies=(\d+) last=\w+ raw=(-?\d+) AF=(-?\d+) RF(?:_wire)?=(-?\d+) key=(-?\d+)")
if meter:
    check(len(meter) == len(host) and all(b[0] > a[0] for a, b in zip(meter, meter[1:]))
          and all(0 <= v <= 255 for row in meter for v in row[1:]),
          f"{meter[-1][0]} meter replies, AF / RF wire reply / key speed current at each report")
slots = rows(r"ft8_test: slot \d+ UTC .*? cand=\d+ dec=(\d+) .*?backlog=(\d+)pr drop=(\d+)pr")
if slots:
    print(f"FT8 primary decodes {sum(n for n, _, _ in slots)} across {len(slots)} slots")
    check(not any(drop for _, _, drop in slots), "zero dropped pairs in FT8 slot summaries")
if errors:
    sys.exit(1)
