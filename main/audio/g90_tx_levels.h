#pragma once

// Signed 16-bit sample peaks before the independent J11 ACC gain. Use the
// original FT8/WSPR reference for every digital mode. A fixed scale keeps
// PSK zero crossings, Olivia windows and all start/stop ramps intact.
#define G90_DIGITAL_PCM_PEAK 28672.0f
#define G90_VOICE_PCM_PEAK   16383.0f
