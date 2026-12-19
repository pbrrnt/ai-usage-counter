# USB serial protocol v1

- UTF-8 JSON, one object per line (`\n` terminator), at most 8 KB.
- 115200 baud, 8 data bits, no parity, 1 stop bit.
- Credentials are never included.

## Finding the display

The app sends `hello` to each USB-serial port and keeps the one that answers:

```
app     → {"type":"hello"}
display → AI_USAGE_DISPLAY 1
```

Firmware from before this message answers `RX accepted: …`, which the app also accepts.

## Usage snapshot (app → display)

Sent on connect, after each refresh, and once a minute.

```json
{"type":"ai_usage","version":1,"updated_at":"2026-12-14T15:30:00.000Z","providers":[{"id":"claude","auth_state":"signed_in","session_pct":42.5,"session_reset_s":8100,"weekly_pct":61,"weekly_reset_s":183600,"lanes":[{"label":"Fable 5","pct":12,"reset_s":183600}]}]}
```

- `*_pct`: 0 to 100, or null when unknown.
- `*_reset_s`: seconds until the limit resets, counted from this snapshot, or null when
  unknown. The display has no clock of its own, so it counts down from the moment the
  snapshot arrives.
- `lanes`: quota meters. The display shows the first two when a provider has no session
  or weekly value (Antigravity).

Unknown providers, unknown fields and invalid lines are ignored.
