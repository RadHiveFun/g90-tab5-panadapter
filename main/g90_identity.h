#pragma once

// Human-readable software name and its URL-safe form for callsign services.
#define G90_PROGRAM_NAME "RadHive G90 Panadapter"
#define G90_PRODUCT      "RadHive-G90-Panadapter"
#define G90_TQ8_FILENAME G90_PRODUCT ".tq8"

// ADIF lengths count the ASCII value only, including internal spaces.
#define G90_ADIF_PROGRAM_ID "<PROGRAMID:22>" G90_PROGRAM_NAME
#define G90_ADIF_PREFIX     "<ADIF_VER:5>3.1.4 " G90_ADIF_PROGRAM_ID " "
