# Tab5 radio settings for the Xiegu G90 and G90S

## Sound and Input in v2.5.1

Select **Input** in the drawer and choose **G90 sound-card adapter (USB)** for I/Q and CAT. Saving a different input restarts the Tab5. The listening controls show G90 AF and RF gain in percent. Drag to preview a value and release to request it. Check the returned value because the radio rounds to its supported steps. A missing CAT reading or an active transmission disables the corresponding control. **Sound** adjusts audio processing on the Tab5.

## G90 settings

Tap the S-meter or use the settings drawer to open the G90 panel. The G90 adapter reports its source and USB status in the space used for the KX3 amplifier. A dash means the radio has supplied no current reading. The receiver polls frequency, mode, meter and TX state between less frequent setting queries. It backs off an unsupported query for 15 seconds. A setting read must be current before that setting can be changed.

| Existing control | G90 action |
| --- | --- |
| Dial, mode and presets | CI-V 03/05 for frequency. Use 26 00 for selected mode and data flag, with 04/06 for legacy radios. Preserve the filter index. FM selects NFM. Accept 0.5–30 MHz. Keep the shared 6 m preset visible. |
| AF gain | 14 01, one volume step per press. The Tab5 maps the observed 28-step range to 0–255 and displays the returned value as a percentage. |
| RF gain | 14 02. The radio displays 1–100%. A press requests three percentage points when a reading is available. The Tab5 encodes the corresponding step on the 0–255 CAT scale. |
| Preamp, attenuator | 16 02 and 11, off/on. |
| AGC, noise blanker | 16 12 and 16 22. The NB switch works independently of the level. With a usable 14 12 reading the level buttons request one of ten steps. Level 5 is shown as 50%. |
| RIT | Use − and + for 10 Hz steps within ±500 Hz. Tap the value to clear RIT. On the upgraded G90S, `21 00` sets and reads the offset. Zero switches RIT off. The Tab5 verifies the resulting value and never issues a separate switch command. |
| Bandwidth | Adjust on the G90S. The gray panadapter header follows CAT `1A 03` for SSB and digital sidebands from 1,000 to 3,000 Hz. Dashes mean no fresh, supported width is available. Tapping BW no longer opens a menu. Holding it retains signal tuning. |
| Meter | 15 02 with nominal S9 at 120. Hide stale readings and suppress the reading during sensed or reported transmit. |
| CW | Local complex-tone detector feeds the existing grid and QSO parser. The receiver uses the Tab5 CW pitch and trim. 14 09 is exposed as raw data only. Keyer speed uses 14 0C, nominal 5–50 WPM. Set sidetone volume on the radio. |
| Digital modes | DiGi selects U-D for FT8, FT4, JS8, WSPR, PSK31/63, Olivia, WeFax and NAVTEX. DiGi-R selects L-D for RTTY. SSTV uses L-D below 10 MHz and U-D from 10 MHz up. Older radios without the CAT data flag fall back to USB and LSB. |
| TX level | Off at boot. TX OFF recalls the last accepted gain in this session. The first enable and + from Off start at −33 dB. In G90.17 the − and + buttons adjust J11 ACC audio drive from −33 to −20 dB in 1 dB steps. Additional + taps at that limit leave the drive unchanged. Set RF power on the radio. |
| PTT | Normal playback requests DTR only. CI-V 1C 00 is a read-only query. The shared ACC sense line confirms the key line, not RF output. RTS, amplifier control, bench tones, raw CAT and KX3 spur calibration stay disabled. |

The [Xiegu CI-V reference](https://xiegu.eu/wp-content/uploads/sites/4/2023/08/XIEGU-RADIO-CI-V-REFERENCE.pdf) and [G90 manual](https://radioddity.s3.amazonaws.com/Xiegu_G90_User_Manual_V4.34_20241023.pdf#page=49) guide the command mapping. The G90-specific manual supplies the AGC labels. The [flrig G90 driver](https://github.com/w1hkj/flrig/blob/master/src/rigs/xiegu/Xiegu-G90.cxx) supplies a comparison for metering, attenuator and key speed. Firmware versions differ. Check support and scaling on the connected G90S, especially AGC, RIT, RF gain, keyer speed and S-meter.

If both frequency and BW show dashes while the spectrum is active, check CAT independently of J2 I/Q. The main dial need not move. Disconnect J12 before restarting the G90S, wait at least ten seconds for its normal dial display, then reconnect J12 to the lower left I/O jack on the head. The Tab5 automatically polls for frequency and mode again.

## Transmit audio and PTT

Use J11 ACC for line input and PTT. Before enabling TX, verify the radio is set for simplex, split and RIT/XIT are off, LINE is selected, VOX is off, and the power and load are suitable. The Tab5 cannot confirm these front-panel choices. See the [G90 manual](https://radioddity.s3.amazonaws.com/Radioddity_G90_User_Manual_V4.41_May_2025.pdf#page=36). Keep remote control on a trusted network. The existing web touch interface can operate the same panel.

**From G90.23, begin at −33 dB again for PSK31, PSK63, Olivia and SSTV.** The Tab5 sends these modes at the same peak as FT8 and WSPR, a 4.86 dB increase over G90.22. The control adjusts the adapter gain. The modulation still shapes the audio, so PSK and Olivia can show lower average RF power even with equal peaks. Check the G90S ALC before increasing drive. The [G90 manual, page 36](https://radioddity.s3.amazonaws.com/Radioddity_G90_User_Manual_V5_June_2025.pdf#page=36) gives an ALC range of 30 to 85 for digital operation via ACC and warns against input overload.

Tap the S-meter to open **G90 settings**. The button beside **TX level** shows the current permission to send audio. After checking the radio and load, tap **TX OFF** to enable transmission at −33 dB. The button changes to **TX ON**. The radio stays in receive until a mode's normal send action.

Switching off and back on with this button recalls the last accepted gain for this connection. For example, if you selected −32 dB and tapped **TX ON** to disable TX, tapping **TX OFF** brings back −32 dB. To start at −33 dB instead, tap **+** from Off. Recall does not resume a transmission or a schedule.

Tap **TX ON** to disable TX immediately from any level. The Tab5 requests release of its own PTT, stops playback and cancels pending sends, including FT8 automatic operation and scheduled WSPR TX. A − tap at −33 dB also switches TX off. Restart, disconnection, lost CAT readiness or a TX guard fault clears the session and its gain memory. The next manual enable starts at −33 dB. The switch controls Tab5 transmissions only. It cannot disable the radio's microphone PTT.

From G90.25 the Tab5 and browser can send pictures on all seven SSTV presets. At 3.730, 7.165 and 7.171 MHz the picker shows LSB and the G90S should report L-D. At 14.230, 14.233, 21.340 and 28.680 MHz the picker shows USB and the G90S should report U-D. The regional band guard checks 1,100–2,400 Hz below the dial on L-D and above it on U-D. If the mode does not match, reselect the preset and wait for CAT confirmation. WeFax and NAVTEX are receive-only. CW transmission via RTS is disabled.

Setting TX level only authorizes a connection. The regular transmit controls still initiate each mode. TX audio is checked in software only. Start any supervised hardware checkout with a suitable dummy load and no amplifier. If changing the project configuration, disable G90_TX for a receive-only build.

The local CW decoder starts with 20 WPM timing and adjusts to received marks. Its signed IF convention follows the existing CW/CW-R audio path. Signal polarity, CW pitch, image rejection, RIT direction, RTTY offsets and reception in interference all need physical verification. The synthetic CW test covers 14, 20 and 26 WPM with additive noise.
