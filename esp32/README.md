# ESP32 Usage Display

This folder contains the ESP32 display project and an isolated build copy of the desktop app. The original `windows/` folder remains unchanged. The desktop app stays responsible for sign-in and fetching provider usage; after each refresh it sends the same usage snapshot to the ESP32 over USB serial.

## Layout

- `host/` — working copy of the desktop app with optional USB serial output. Its app identifier matches the existing app so an installed update can reuse the provider WebView profiles and settings.
- `firmware/` — Arduino/PlatformIO firmware for the ESP32-2432S024 display.
- `PROTOCOL.md` — serial payload format shared by both sides.

The ESP32 only receives usage percentages and reset labels; it never receives provider cookies or tokens. To use existing sign-in sessions, install the build from this working copy as an update to AI Usage Counter. Running the development copy alongside the installed app can make both instances access the same provider profiles, so close the installed app before launching the development copy.

## First connection

1. Build and flash `firmware/` to the ESP32.
2. Close any serial monitor using the board's COM port.
3. Start AI Usage Counter and open Settings → ESP32 Display.
4. Select the board's COM port and connect at 115200 baud.

For a local development run, run `npm ci` and `npm run tauri dev` from `host/`. To build an update installer, run `npm ci` and `npm run tauri build` from `host/`; install the package over the existing app to keep its app data. Version 1.4.2 has been built and installed. To build the firmware, run `python -m platformio run` from `firmware/`; add `--target upload --upload-port COM3` to flash it.

Opening a serial connection can reset the ESP32. The firmware waits for its next JSON line and then redraws the screen.

## Board note

The provided store listing identifies the family as ESP32-2432S024 with a 2.4-inch 240×320 display. The family is sold in N/R/C touch revisions and some pin assignments differ. The firmware defaults to the commonly listed ILI9341 and backlight GPIO 27 setup. If the screen stays dark, check the revision and the backlight pin in `firmware/include/board_config.h` before changing other settings.
