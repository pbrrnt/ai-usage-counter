# ESP32 Usage Display — Work Context

Updated: 2026-12-17

## User constraints

- Treat the existing project as read-only source material.
- Do not modify files under `windows/` or other original project files.
- Keep all ESP32 work under `esp32/`.
- Target hardware: ESP32-2432S024, 2.4-inch 240×320 screen. Shopee listing images identify the board family, not the N/R/C revision.
- Goal: show live usage on the board and eventually use it away from the PC.

## Current implementation

- `host/` is an isolated working copy of the Windows Tauri app. It retains the original Tauri identifier (`com.ai-usage-counter.app`) so an installed update can reuse the app's provider WebView profiles and settings. The original `windows/` source remains untouched.
- Host Settings has an ESP32 Display section to list/select a serial port, connect/disconnect, and send usage snapshots.
- Host sends UTF-8 JSON, one object per line, at 115200 baud. The schema is in `PROTOCOL.md`.
- `firmware/` is an Arduino/PlatformIO LVGL 8.3.11 firmware using TFT_eSPI/ILI9341 and ArduinoJson. It renders provider session/weekly bars and up to two quota lanes.
- Firmware defaults to backlight GPIO 27. The exact board revision is not identified; some ESP32-2432S024 revisions use a different backlight pin. See `firmware/include/board_config.h`.

## Latest status (2026-12-17)

- The isolated desktop app version 1.4.2 is installed. Its Settings UI has an ESP32 Display connection-status sync and same-port reconnect handling; the status is queried from the Rust serial backend so reopening Settings does not show a false disconnect.
- Host sends credential-free UTF-8 JSON snapshots as newline-delimited records at 115200 baud over COM3. A pySerial diagnostic sent five 443-byte snapshots; the ESP32 logged `RX accepted` for all five, confirming UART receive and JSON parsing.
- User visually confirmed the ESP32 now shows the usage page with colors and usage values. The latest confirmed firmware formats percentages correctly and is noticeably clearer.
- Root causes fixed: integer JSON values were rejected by an `is<double>()`-only check; LVGL's built-in formatter has float support disabled by default, while the display code used `%.0f`; the weekly bar overlapped its label; usage text was too small/low-contrast. Firmware accepts integer and decimal JSON numbers, rounds percentages and prints them with `%d`, uses brighter colors and Montserrat 12 labels, and separates labels from bars.
- The firmware also uses a 2048-byte JSON document (real snapshots are under 1 KB) to avoid placing an 8 KB document on the ESP32 loop task stack. Receive/parse state and UART diagnostic output remain enabled.
- Latest firmware build succeeded and was flashed to COM3 with hash verification. Resource use: about 27.6% RAM and 38.0% flash.
- Read-only reference from neighboring `C:\time record and cash withdrawal`: its bring-up sketch waits 500 ms after `Serial.begin()`, its `tools/serial_read.py` reads UART logs with pySerial, and its board checklist recommends testing hardware in steps. Used as a diagnostic reference only; no files in that repo were changed.
- Earlier orientation trials: rotation 2 appeared upside-down and rotation 1 was sideways. Current firmware is rotation 0, 240×320 portrait, single-column provider rows. User confirmed that orientation and layout.
- Earlier receive issue after installing 1.4.2: ESP32-2432S024 family board is configured for TFT_eSPI `ILI9341_2_DRIVER`, and that firmware is already flashed.
- Night mode is implemented in firmware with a persistent DAY/NIGHT toggle, near-black palette, dimmer backlight, and softer meter colors. The user confirmed touch did not respond after the first attempt. A COM3 boot-log diagnostic identified the active fallback as XPT2046 resistive touch; earlier capacitive-controller/IRQ assumptions were incorrect. The current firmware now runs TFT_eSPI's four-corner touch calibration on first boot, saves the resulting values to Preferences, and loads them on later boots. The next user step after flash is to touch and hold each indicated corner until the calibration marker advances.
- Header layout now reserves separate areas for the title, local time, host status dot, and DAY/NIGHT button. Snapshot timestamps arrive as UTC ISO-8601 (`Date.toISOString()` from host); firmware converts to Asia/Bangkok UTC+7 and shows `HH:MM`. Status dot is green after a valid host snapshot and red after 3 minutes without one.
- After each firmware upload, reconnect COM3 from AI Usage Counter Settings; reopening the installed app leaves the serial bridge disconnected until Connect is pressed. User reported usage values and meters returned after reconnect. The current firmware was uploaded and verified on 2026-12-17; the board is waiting for first-run four-corner calibration. Once calibration is complete, reopen the app and connect COM3 again.

## Completed and verified

- Created all work under `esp32/`; `windows/` remains unchanged.
- `npm ci` and `npm run build` completed in `host/`.
- `cargo check` completed in `host/src-tauri/`.
- Latest PlatformIO firmware build succeeded; resource use is about 27.8% RAM and 40.5% flash.
- Uploaded firmware to COM3. The chip identified as ESP32-D0WD-V3 and flash verification succeeded.
- Host bridge was opened and Settings showed `Connected to COM3 at 115200 baud`.
- Version 1.4.2 was built and installed over the existing app; after relaunch it connected to COM3 at 115200 baud and showed fresh Codex usage (71%).
- pySerial received five `RX accepted: 443 bytes` responses from the ESP32 during direct JSON transfer.
- User visually confirmed the LCD shows the usage page, readable percentage values, and clearer colors/text after the latest firmware flash.
- Earlier night-mode/touch firmware build succeeded and upload hash verification passed. The first user verification showed touch still did not work; a later serial boot log confirmed fallback to XPT2046 resistive touch.
- The latest firmware build contains persisted four-corner resistive calibration, Thailand local-time formatting, a non-overlapping header, and a green/red recent-snapshot indicator. Build and upload succeeded with hash verification; the board log confirms calibration is not yet stored and has entered first-run calibration.

## Current limitations / state

- The host source still contains separate code files under `esp32/host`, but its configured app identifier matches the original app. Version 1.4.2 is installed and can use the existing app data. Avoid running both the installed app and development build at once because both use the same provider profiles.
- Provider usage on the board depends on the installed host app currently showing signed-in provider usage; the host sends snapshots after refresh. Antigravity also requires its local application/language server to be running.
- Current firmware is serial-only; it does not yet join Wi-Fi or fetch usage on its own.
- Existing provider methods are not equally portable: Claude/Codex use logged-in WebView requests, Gemini scrapes a web page, and Antigravity reads a local process. Direct ESP32 authentication for all of them would require a larger rewrite and still could require reauthentication.
- A persistent host/server profile can reduce repeated logins, but no design can guarantee a provider will never expire or revoke a session. Do not put account passwords or long-lived session cookies in firmware. API keys may use separate API billing rather than subscription usage.
- Current agreed architecture: installed AI Usage Counter fetches usage as usual and sends credential-free snapshots over COM3; the ESP32 is a display-only accessory and requires the app and USB connection.
- `npm ci` reported seven inherited dependency audit findings (2 moderate, 5 high); dependencies were not upgraded.

## Useful commands

- Host frontend build: `npm run build` in `esp32/host/`.
- Run host development app: `npm run tauri dev` in `esp32/host/`.
- Firmware build: `python -m platformio run` in `esp32/firmware/`.
- Firmware upload: `python -m platformio run --target upload --upload-port COM3` in `esp32/firmware/`.

## Next steps

- Have the user touch and hold the four marked display corners during calibration. Then reopen/connect AI Usage Counter on COM3 and verify usage, local time, host dot, and DAY/NIGHT toggle. The previously identified board touch controller is XPT2046 resistive.





