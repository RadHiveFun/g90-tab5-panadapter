# Tab5 G90 Wi-Fi updates

## Check GitHub on the Tab5 from G90.28

The Tab5 checks the [RadHive G90 repository](https://github.com/RadHiveFun/g90-tab5-panadapter) when connected and idle. The first check is about 30 seconds after connecting, then every six hours. Failed checks retry after ten minutes. Only the small release list is fetched automatically. G90.27 and older builds require a local update first.

1. Tap the version in the bottom bar of the Tab5. Choose **Check now** to refresh the list. A newer release appears in the bar and the Reader.
2. Finish sending and turn WSPR TX off. Choose **Download now** to verify the signed package in the inactive app slot. Dismissing the window leaves the transfer running. Keep the Tab5 powered.
3. After verification, choose **Install & restart** on the Tab5. Dismiss to wait. Powering down before this second confirmation leaves the current firmware selected and discards the offer to install the staged copy. The next download must be confirmed again.

The browser displays GitHub progress and cannot confirm either step. Its version label still accepts a signed local file when idle. The Tab5 reserves the playback path during download and again when installing. TX starts off after a restart.

A failed check can mean the stable feed is unpublished, the network is unavailable or the Tab5 clock has not synchronized. Local uploads continue to work without GitHub.

## Release names and compatibility

The Tab5 and browser display **v2.5.1-G90-r31**. A Tab5 on G90.30 will offer **v2.5.1-G90.31** before installation. Both names identify the same update. The signed file is named `v2.5.1-G90.31.g90`.

The public release title and source tag use `vX.Y.Z-G90-rN`. A second tag, `vX.Y.Z-G90.N`, points to the same source commit. Older updaters use that exact spelling for the application version, feed, folder and file. Keep the two tags together and leave earlier releases unchanged. The status API exposes `update.running_label` and `update.target_label` for display. Use the original `running`, `latest` and `ota_ver` values for software comparisons and approval checks.

## Install from a browser

1. Finish the QSO, stop any queued sends and turn WSPR TX off. On **G90.18 and earlier**, also set the Tab5's **TX level** to **Off**. Starting with **G90.19** an idle TX level may remain enabled. The version currently running controls admission. Keep the Tab5 powered. The radio and adapter can stay disconnected.
2. Connect the computer or phone to the same trusted local network. Open the Tab5's numeric IPv4 address over HTTP, using the address shown on your own Tab5. Refresh the page if it was open during an earlier upgrade.
3. Tap the firmware version in the bottom bar of the web page, select the signed **.g90** file and confirm. Keep the page open. Other web requests and streaming may pause for several minutes. The browser percentage tracks bytes sent. Wait for the Tab5 to verify the file.
4. When the version label turns green, select it and confirm the restart in the browser or on the Tab5. Reload the page and check the new version. TX starts off.

A successful upload selects the new app for the next boot. Dismissing the message leaves it selected and TX inhibited. Any subsequent power cycle boots that selection. If the upload fails, check the error on the version label, ensure the Tab5 is reachable and retry. A USB connection is only needed to install initial support on versions through G90.12 or for recovery.

G90.19 reserves the playback endpoint before writing flash. It refuses a busy radio, an existing playback owner, an active digital sequence or a scheduled WSPR transmission. While the update is held, the TX button still shows the operator's setting. Sending, enabling TX and adjusting gain are inhibited. Switching TX off remains available. A failed transfer releases the reservation. The previous permission remains valid only on the same healthy connection, and switching off or losing the link clears it. Reboot always starts with TX off. The Mac uploader checks the running firmware's `ota_idle_tx` capability and retains the older preflight rule when that capability is absent.

## Check the download

From the repository root, use the ESP-IDF Python environment to verify the bundled update with the public key in [g90_ota_key.h](../main/net/g90_ota_key.h).

```sh
python -B tools/g90_ota.py verify firmware/Tab5/v2.5.1-G90.31/v2.5.1-G90.31.g90
```

The [release folder](../firmware/Tab5/v2.5.1-G90.31/) includes checksums, the signed update, the installer and product pages, the license and matching source code. Keep those files together when hosting the pages.

You can compile the project and program a Tab5 by USB using the [build instructions](../README.md#build-from-source). The RadHive signing key is required only to create updates accepted by a RadHive installation. If you maintain your own builds, use your own key pair, keep the signing key private and install your public key in the first build over USB.

## Verification and recovery

The server accepts local, operator-initiated uploads at `POST /api/ota`. The request must use the device's numeric Host, same subnet, matching Origin if present and the custom header `X-G90-OTA: 1`. HTTP is unencrypted and has no per-user login. Anyone on that subnet with a valid package can stage it. Use a trusted network and keep the web server private.

The signed envelope covers the length, SHA-256 of the full app and the first 288 bytes of the ESP32-P4 image. The Tab5 checks the G90 project, version, slot capacity and ECDSA P-256 signature before writing. It accepts a newer version or the same version with the same ELF digest. It verifies the streaming digest and ESP-IDF image before selecting the new boot slot. A lost transfer leaves the running application selected. A bad image can never be selected by the upload handler without passing those checks.

The application confirms the trial boot at the end of startup. With rollback enabled in the installed bootloader, a reset before that confirmation causes the bootloader to return to the previous valid application. This check covers startup, not a live CAT or I/Q test. A disconnected adapter is a supported startup state.

USB recovery must account for the active slot. Read the boot or OTA log and check the partition table and OTA selection first. The app addresses are `ota_0` at `0x10000` and `ota_1` at `0x930000`. Keep the last working app available. The existing bootloader, partition layout, settings, logs, adapter and G90S firmware are outside the OTA package.
