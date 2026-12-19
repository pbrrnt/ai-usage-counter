# ESP32 Usage Display

A 2.4-inch USB display that mirrors AI Usage Counter: session and weekly usage, time
until each limit resets, the local time, and whether the app is sending.

- `firmware/` — PlatformIO/LVGL firmware for the board.
- `PROTOCOL.md` — what the app and the display say to each other.
- The PC side is part of the app: `windows/src-tauri/src/esp32_serial.rs` (port and
  auto-connect) and `windows/src/esp32Protocol.ts` (snapshot contents).

The display only receives percentages and reset times, never cookies or tokens. It needs
the app running and the USB cable.

## Use

Plug it in. The app finds it on any COM port, at startup and after replugging. Settings →
ESP32 Display shows the connection and can disconnect it.

## Flash

Quit the app (or press Disconnect), then from `firmware/`:

```
python -m platformio run --target upload --upload-port COM3
```

Until the touch panel is calibrated the button reads SET TOUCH: touch the screen anywhere,
then the four red marks. The result is stored and survives later flashes.

## Board notes

- ESP32-2432S024 with a resistive XPT2046 touch panel, ESP32-D0WD-V3, ILI9341 240×320.
- Other revisions may differ: if the screen stays dark, check the backlight pin in
  `firmware/include/board_config.h` (GPIO 27 here, 21 on some).
- The clock is fixed to UTC+7 in `firmware/src/main.cpp`.
- LVGL's formatter is built without float support: print rounded integers, never `%f`.
