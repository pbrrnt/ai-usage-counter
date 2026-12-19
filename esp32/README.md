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
ESP32 Display shows the connection and can disconnect it. If the app doesn't find it
within about 15 seconds, it tries again a minute later.

| On screen | Meaning |
|---|---|
| `2h 15m`, `2d 3h` at the right of a row | Time until that limit resets. Empty when the provider doesn't say. |
| Green / red dot | Data arrived in the last 3 minutes / it didn't. |
| DAY / NIGHT button | Switches theme; it names the mode you switch to. Remembered after power-off. |
| SET TOUCH button | The touch panel isn't calibrated yet. |

Both themes are dark. DAY uses bright colors at full backlight; NIGHT uses a black
background, muted colors and about 20% backlight, for a dark room.

### Calibrate the touch panel

Needed once; the result is stored and survives later flashes.

1. Touch the screen anywhere.
2. Press each of the four red marks for about half a second, then let go. The panel senses
   pressure, so a fingernail or blunt stylus works best.

Each mark waits 30 seconds. If one times out, start again from step 1.

## Flash

Quit the app (or press Disconnect), then from `firmware/`:

```
python -m platformio run --target upload --upload-port COM3
```

## Troubleshooting

The board logs to serial at 115200 baud. Quit the app first, since it holds the port.

| Log line | Meaning |
|---|---|
| `RX accepted: N bytes` | A snapshot was received and shown. |
| `Touch at X,Y` | A touch was registered, in screen pixels. The button is at the top right. |
| `Touch: not calibrated…` | Calibration is needed. |
| `Touch: XPT2046 did not answer…` | The touch chip wasn't found. Check the pins. |

## Board notes

- ESP32-2432S024 with a resistive XPT2046 touch panel, ESP32-D0WD-V3, ILI9341 240×320.
- Other revisions may differ: if the screen stays dark, check the backlight pin in
  `firmware/include/board_config.h` (GPIO 27 here, 21 on some).
- The clock is fixed to UTC+7 in `firmware/src/main.cpp`.
- GPIO 33 is the XPT2046 chip select, but the capacitive-touch probe at boot uses it as I2C
  SDA. It must be set back to an output afterwards or touch stops working.
- The calibration marks are inset from the edges; `buildTouchCalibration()` extrapolates to
  the edges. Keep that in step with the `MARK_*` positions.
- LVGL's formatter is built without float support: print rounded integers, never `%f`.
