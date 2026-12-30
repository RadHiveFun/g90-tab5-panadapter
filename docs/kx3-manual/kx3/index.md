# G90 Panadapter guide

RadHive G90 Panadapter runs on the M5Stack Tab5 with a Xiegu G90 or G90S and the RadHive G90 adapter board. This guide is available offline on the Tab5 and in the browser.

## Connect and start

1. Connect the adapter to the radio's I/Q output at J2. Leave J12 CAT disconnected.
2. Power on the radio first. Wait at least ten seconds and check for the normal dial display.
3. Connect J12 CAT, connect the adapter to the Tab5 USB host and start the Tab5. Under **Input**, select **G90 sound-card adapter (USB)**. A source change requires a restart.
4. Check the spectrum, frequency and mode. The dial should appear without tuning. Disconnect J12 before restarting or shutting down the radio.

## Available operating pages

- [Spectrum and tuning](kx3/panadapter.md) covers the waterfall, spots, RIT and live bandwidth.
- [Settings and audio](kx3/settings.md) explains Listening, Sound, Input and G90 controls.
- [Digital modes](kx3/digital.md) covers FT8, FT4, JS8 and WSPR.
- [RTTY](kx3/rtty.md) explains the dial and tone pair. Choose PSK31/63 or Olivia on the mode board for other text modes.
- Use [SSTV](kx3/sstv.md) for pictures, WeFax for weather charts and NAVTEX for maritime text.
- [CW](kx3/cw.md) explains local decoding and the radio keyer.
- See [Browser and time](kx3/network.md), [Logs and microSD](kx3/logging.md) and [Troubleshooting](kx3/troubleshooting.md).

## Build boundaries

TX starts off. Check [TX level](kx3/settings.md) before enabling audio. Set RF power, filter width and CW keying on the G90. CW transmit from the Tab5, amplifier control and direct radio terminal commands are disabled.
