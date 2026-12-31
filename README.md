# RadHive G90 Panadapter

![M5Stack Tab5 mounted above the Xiegu G90S, showing the live spectrum and waterfall at 14.074 MHz](docs/images/g90-tab5-complete-receiver.jpg)

This firmware brings the spectrum display, waterfall and radio controls of [QRP-Atlas](https://github.com/SteffenLav/QRP-Atlas) (formerly QMX Panadapter) by Steffen Lav (OZ1LAV) to the M5Stack Tab5 with a Xiegu G90 or G90S. RadHive based this port on the Elecraft KX3 adaptation of upstream v2.5.1.

> **Adapter board required.** To use the Tab5 as a panadapter with the Xiegu G90 or G90S, you need the RadHive G90 adapter board. It digitizes the radio’s I/Q signals and sends them over USB to the Tab5 for the live spectrum and waterfall displays.
>
> The board will go on sale at [elekitsorparts.com](https://elekitsorparts.com/).

| Tab5 mounted above the G90S | RadHive G90 adapter board |
| :---: | :---: |
| [![Tab5 above a Xiegu G90S with the Panadapter button at the top left of the mode menu](docs/images/g90-tab5-mode-menu.jpg)](docs/images/g90-tab5-mode-menu.jpg) | [![Adapter connected to the G90S with CAT, I/Q, USB-C and ACC cables](docs/images/g90-adapter-ports-and-connections.jpg)](docs/images/g90-adapter-ports-and-connections.jpg) |
| Tap **Panadapter** in the upper left to see the spectrum and waterfall. | One USB-C cable carries I/Q and CAT data from the board to the Tab5. |

Photos from [Building a Standalone Panadapter for the Xiegu G90](https://elekitsorparts.com/building-a-standalone-panadapter-for-the-xiegu-g90/) on ELEKITSORPARTS. The article also covers wiring, assembly and the 3D-printed stand.

Copyright © 2026 Steffen Lav (OZ1LAV)  
Copyright © 2026 RadHive (G90 and G90S modifications)

Modified for the Xiegu G90 and G90S by RadHive, December 2026.

RadHive G90 Panadapter firmware is released under the [GNU General Public License v3.0 (GPL-3.0)](LICENSE).

From G90.24, PSK Reporter identifies the decoder as **RadHive G90 Panadapter** followed by the firmware version. For questions about this port, [contact RadHive](https://elekitsorparts.com/contact-us/) or email [hamgearusa@gmail.com](mailto:hamgearusa@gmail.com).

## Tab5 firmware · v2.5.1-G90-r31

[Download the signed Wi-Fi update](firmware/Tab5/v2.5.1-G90.31/v2.5.1-G90.31.g90) · [Matching source ZIP](firmware/Tab5/v2.5.1-G90.31/RadHive-G90-Panadapter-v2.5.1-G90.31-source.zip) · [Checksums](firmware/Tab5/v2.5.1-G90.31/SHA256SUMS.txt)

**v2.5.1-G90-r31** follows [KX3 v2.5.1-KX3-r1](https://github.com/RadHiveFun/kx3-tab5-panadapter/releases/tag/v2.5.1-KX3-r1). In FT8 and FT4, tap **SS** to switch between signal timing and the Tab5 clock. **Save** preserves manual hour and minute edits. Hold **SS** and release on the minute to set seconds to zero. Screenshots and downloaded logs use G90 filenames.

**Updating from G90.30** will show `v2.5.1-G90.31` when this update is offered. After installation, the Tab5 and browser show `v2.5.1-G90-r31`. [How the version names work](docs/ota.md#release-names-and-compatibility).

**G90.30 identifies this port as RadHive G90 Panadapter.** QRZ and HamQTH use the URL-safe name `RadHive-G90-Panadapter`. New ADIF logs, exports, eQSL and LoTW uploads use the full name. The WSJT-X UDP sender ID has also changed. If your logging software filters by sender, select **RadHive G90 Panadapter**. Existing SD folders and log files stay in place.

**G90.29 keeps CAT connected during FT4 and FT8 audio recovery.** After ten minutes of idle receive slots without a decode, the Tab5 refreshes its spectrum floor on the next I/Q batch. This keeps the USB stream open and avoids the brief loss of frequency, mode and bandwidth caused by reopening CAT. A real capture overrun still stops the stream for recovery.

If you run G90.13 through G90.27, install this version using the signed Wi-Fi update above. Open the Tab5’s numeric IP address in your browser, select the firmware version in the bottom bar and choose the downloaded .g90 file. Confirm the restart after verification.

From G90.28, the Tab5 checks this repository for newer signed firmware. Tap the version on the Tab5 to check manually. Choose **Download now** to verify an available update, then **Install & restart** when you are ready. Both steps require confirmation on the Tab5. The browser still accepts signed local files.

This release follows [QRP-Atlas v2.5.1](https://github.com/SteffenLav/QRP-Atlas/tree/4af636d9f4d1f6a0178001fc780580ae4141b00e) and the matching KX3 port. It includes the 12-tile mode picker, revised settings drawer, Sound and Input controls, JS8 chat updates, live WSPR waterfall while waiting for a slot and improved browser streaming.

**Protect your log.** Keep the Tab5 powered during updates and log rotation. Back up your station log regularly. Simulated power cuts during log rotation caused incomplete or missing records in some tests on both G90.29 and G90.30.

**Testing.** The G90.30 updater accepted the signed candidate in an offline replay. Host tests covered the FT8 and FT4 clock controls, GPS guidance and browser labels. Other offline tests checked callsign lookup requests, ADIF headers, older archive layouts, the LoTW program name and WSJT-X messages. The GitHub updater tests cover both app slots and reject damaged packages. Automatic RTTY speed and shift detection missed the ten-second target in 8 of 425 synthetic cases on all three ports. Select a known speed and shift manually if needed. The previous [G90.30 package](firmware/Tab5/v2.5.1-G90.30/) remains available.

RadHive adapted [QRP-Atlas by Steffen Lav (OZ1LAV)](https://github.com/SteffenLav/QRP-Atlas) for the Xiegu G90 and G90S under [GPL-3.0](LICENSE). On GitHub, select **Download raw file** on the package page. The signed update is for a Tab5 already running G90.13 or later. The radio and adapter run separate firmware.

Follow the [Wi-Fi update guide](docs/ota.md) to install and restart. TX starts off after restart. The 500 ms audio stall limit remains in effect.

## Connect the radio

1. Start the G90 with J12 CAT disconnected. Turn on the Tab5 second. Wait at least ten seconds and check that the radio shows its normal dial before connecting J12. Disconnect J12 again before restarting the radio.
2. Check that J2 supplies the spectrum and waterfall and that J12 supplies frequency and mode. The gray BW readout follows the receiver. Adjust bandwidth on the radio.
3. Tap the S-meter to open [G90 settings](docs/radio-settings.md). TX starts off. Check the J11 ACC connection and radio settings in the guide before enabling TX. The Tab5 TX button controls permission to send audio. Each mode has its own send control.

The [bundled G90 manual](docs/kx3-manual/kx3/index.md) covers the shared controls and G90 operation. Use the IP address shown on the Tab5 to open the browser interface. On networks with mDNS, the Tab5 also advertises `g90.local`. Use the numeric IP address for local firmware uploads.

## Build from source

Activate ESP-IDF **v5.5.5** with ESP32-P4 support and Git available. From the repository root, run

```sh
idf.py -B build-g90 build
python -B tests/verify_image.py
```

The build uses the checked-in `sdkconfig`, [dependency lock template](tools/dependencies.lock.in) and [component patches](tools/patches/tab5.patch). On first use it retrieves pinned components. For a local mirror, set `TAB5_ARCHIVES` to a directory containing the four ZIPs listed in [dependencies.cmake](tools/dependencies.cmake). The output is `build-g90/tab5_g90_rx.bin`. Back up the Tab5 and check the active OTA slot and partition table before USB programming.

To run the offline tests with Clang, AddressSanitizer, UndefinedBehaviorSanitizer and Node.js, use

```sh
python3 -B tests/run.py
python3 -B tests/user_labels.py
node tests/ota_web.js
node tests/web_stream_pacing.cjs
python3 -B tools/check_tx_guard.py
```

To replay the GitHub updater with the ESP-IDF Python environment, run `python -B tests/ota_github.py firmware/Tab5/v2.5.1-G90.31/v2.5.1-G90.31.g90`.

For the optional interface comparison, set `TAB5_KX3` to a matching KX3 development checkout containing the upstream v2.5.1 tag and run `python3 -B tests/check_interface.py`.

## Source and licenses

The bundled components retain their own licenses and notices. See [minimp3](components/minimp3/LICENSE), [Forge](main/net/www/FORGE-LICENSE.txt), [ft8_lib](components/ft8_lib/LICENSE), [Tab5 BSP](components/m5stack_tab5/LICENSE), [UAC](components/espressif__usb_host_uac/LICENSE) and [ST7123](components/espressif__esp_lcd_touch_st7123/license.txt). The adapter v1 header and test fixtures are local snapshots. The firmware does not import the adapter or either KX3 application at build time.
