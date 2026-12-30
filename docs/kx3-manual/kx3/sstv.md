# SSTV on the G90 and G90S

## Receive a picture

1. Start the G90 with CAT disconnected. Wait at least 10 seconds for the normal dial, then connect CAT and the Tab5 adapter with RX I/Q. Leave the radio in receive with RIT off.
2. Choose **SSTV** in the mode picker, or **Radio → Switch to SSTV** in the browser. Tap the frequency button to select a channel. Try **14230 kHz USB** on 20 m.
3. Check the dial and signal bar. Below 10 MHz the SSTV button shows **LSB** and the G90S selects **L-D**. At 10 MHz and above it shows **USB** and the radio selects **U-D**.
4. Wait for a picture header. Automatic reception supports Robot 36, Martin M1 and M2, and Scottie S1 and S2. If you joined late, use the manual buttons on the right for Robot 36, Martin M1 or Scottie S1. **Clear** starts a fresh reception.

## Save and view

With a mounted TF (microSD) card, the receiver automatically saves pictures as BMP files under `qmx-panadapter/sstv/`. **Save** writes the current picture. **Saved pictures** opens the upstream browser. Without a card you can still receive and view the current image.

Pictures made with the earlier KX3 development receiver stay on the card. Their long filenames and different BMP format keep them out of the upstream list. Use the card on a computer to view those files.

## Send a picture

Connect TX audio, set your callsign and check the simplex dial and audio drive. Transmission uses the same sideband as reception. For example, check for **L-D** at **7165 kHz** or **U-D** at **14230 kHz**. Wait for the radio to confirm the mode before sending.

Tap **Choose picture to send**, select a picture or your card, choose **Send this one**, then choose Robot 36, Martin M1 or Scottie S1. **Transmit picture** keys the radio. **Stop** interrupts transmission and requests receive.

The web page also accepts pictures from your computer. These are stored in `qmx-panadapter/sstv/tx/`.
