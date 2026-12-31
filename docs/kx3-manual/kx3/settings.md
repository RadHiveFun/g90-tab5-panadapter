# G90 settings and audio

## Radio controls

Tap the S-meter or open **G90 settings** in the drawer. AF and RF gain, preamp, attenuator, AGC, noise blanker and RIT use the G90 CAT link. A dash means no current reading. Adjust bandwidth on the radio. Hold the gray BW readout to tune the dial to a signal.

## Audio source and listening

Open **Input** and select **G90 sound-card adapter (USB)** for 48 kHz stereo I/Q and CAT. Saving a different source restarts the Tab5. Line input uses the Tab5 jack without the USB radio link.

The listening controls include speaker volume and the radio's AF and RF gain. Release a radio slider to request the change. The radio can round to an available step. Check the returned percentage. **Sound** adjusts the local audio processing. Set RF output power on the radio.

## TX level

J11 ACC carries transmit audio and PTT. Check LINE input, simplex operation, split off, RIT/XIT off, VOX off and suitable power and load on the radio. The Tab5 cannot verify all these settings.

TX starts off. Tap **TX OFF** to enable Tab5 audio. This alone leaves the radio in receive. The first level is -33 dB. Adjust in 1 dB steps up to -20 dB and check ALC. Tap **TX ON** to disable audio and request PTT release. Enabling again recalls the last level on this connection. The plus button from Off starts at -33 dB. Restart, USB loss, CAT expiry or a guard fault clears recall.

## RX spur filter

The G90 uses the adapter’s I/Q signal without spur correction. Check the I/Q cable, power supply and USB connections if unwanted lines appear.

## Display customization

Use the browser drawer table to customize the Tab5 layouts. See [Spectrum and tuning](kx3/panadapter.md) for presets.

## Firmware updates

Finish sending and turn WSPR TX off. Leave the radio receiving and keep power connected. Updates apply only to the Tab5.

From G90.28, tap the version on the Tab5 to check GitHub. Choose **Download now** to fetch and verify the signed G90 package. Choose **Install & restart** on the Tab5 to switch to it. Dismiss to wait. Powering off before the second confirmation discards the pending GitHub update.

For a signed file on your computer, open the Tab5 web page at its numeric IP address. Select the version label and choose the .g90 file. A verified local upload is already selected for the next boot. Confirm the restart separately.
