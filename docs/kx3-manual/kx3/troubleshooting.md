# G90 troubleshooting

## Radio connection

If the waterfall moves but the dial is missing, check J12 CAT separately from J2 I/Q. No dial movement is required. If restarting, disconnect J12, start the G90 first, wait at least ten seconds for its normal display and reconnect CAT. Start the Tab5 second.

## Spectrum and unwanted lines

Check that **Input** uses the G90 USB adapter. Check the stereo I/Q cable and the USB connection. A live dial alone confirms only the CAT link.

## Digital decodes

Check clock sync, frequency, mode and passband. FT8, FT4, JS8, PSK, Olivia and WSPR use U-D. RTTY uses L-D. For WSPR, allow a complete two-minute interval. For CW, match the pitch to the radio.

## Transmission

Check [G90 settings](kx3/settings.md), J11 ACC, LINE input and the selected sideband. Wait for receive and a fresh dial and mode. A link failure clears TX permission. Check the cause before enabling again.

## Display or listening quality

Check the spectrum range and smoothing. Use the listening controls for local audio and Sound for processing. AF and RF change the radio itself.

## Help and updates

Connect to Wi-Fi and tap the version on the bottom bar to check GitHub. For a signed file on your computer, select the version label in the browser. See [Firmware updates](kx3/settings.md). If verification fails, keep the running version and check the package and network.
