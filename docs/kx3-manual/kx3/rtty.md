# RTTY

## Setup and decoding

Opening the page requests **L-D**. Wait for G90 CAT confirmation.
The Tab5 decodes the adapter's I/Q samples. Use a passband that includes both tones. The page starts with 45.45 baud and
170 Hz shift when no saved choices exist.

Tap between the two received tones and align both with the orange mark/space
markers. AFC can follow a small tuning error. Reverse swaps the interpretation
of mark and space; use it if the polarity is wrong. Squelch limits noise text.
Clear text clears the decoded text without changing the radio frequency.

## Send

Check [G90 settings](kx3/settings.md) and J11 ACC with LINE input.
Select the tone pair on the waterfall. The Tab5 generates mark and space
audio at the chosen baud, shift and polarity. The adapter keys the radio and returns
it to receive. If the selected tones fall outside the transmit audio range,
the send operation can move the dial to keep the same RF tone pair.

During transmission the Tab5 pauses the RTTY decoder. The Tab5 and browser
show sent text in red. Decoding resumes automatically when the G90 returns to receive.

**CQ** starts a transmission. Select a callsign for **Answer**, **Exch** or
**73**. **Type** sends text as you enter it. **STOP** discards queued text
and returns to receive. Completing a message, three seconds of typing
inactivity or leaving the page also ends the transmission. Each transmission
has a 180-second limit. The same controls are available in the browser.

## Log a contact

Tap a callsign in the decoded text, then select **Log** on its contact card.
In the browser, click the decoded callsign and choose **Log...**. Review the
callsign, reports and exchange, then press **Log** to save the contact as RTTY.
Opening the form leaves the radio in receive.

## Dial, audio tuning and logged frequency

**Dial** follows the G90 VFO. Tap the heading to enter a radio dial frequency.
On the waterfall, tap between the two tones to set their audio centre while
the radio stays on the same dial frequency. The receive status shows the audio
offset in Hz. The decoder accepts centres from −3000 to +4500 Hz relative to
the dial. To reach a signal further away, tune the dial first. Selecting an
RTTY spot by callsign places the reported MARK at the configured audio pitch.

To choose the ADIF frequency on the Tab5, tap the **baud/shift** button,
then tap **Log: MARK** or **Log: Centre** to switch. In the browser, use
**Log frequency**. Both controls share the same saved setting. MARK is the
initial selection. AFC contributes its correction once it has locked to a station.

In L-D, subtract the MARK audio frequency from the dial to get the RF MARK.
With 915 Hz MARK pitch, selecting a 14.085000 MHz MARK spot sets the dial to
14.085915 MHz. At 170 Hz shift and normal polarity the centre is 85 Hz
below the RF MARK.

## No text or garbled text

Check baud, shift, polarity, alignment and squelch. If automatic detection takes too long, select the known baud and shift manually.
