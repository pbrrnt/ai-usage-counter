#pragma once

// ESP32-2432S024 family. Backlight is GPIO 27 on the selected default setup;
// some seller revisions use GPIO 21 instead.
#define DISPLAY_BL_PIN 27
#define DISPLAY_WIDTH 240
#define DISPLAY_HEIGHT 320
#define DISPLAY_ROTATION 0  // Upright portrait orientation for the 240×320 panel.
#define SERIAL_BAUD 115200
#define MAX_SERIAL_LINE 8192
