# USB serial protocol v1

- Encoding: UTF-8 JSON, one object per line (`\n` terminator).
- Serial: 115200 baud, 8 data bits, no parity, 1 stop bit.
- Direction: host bridge → ESP32.
- Credentials: never included.

Example:

```json
{"type":"ai_usage","version":1,"updated_at":"2026-12-14T15:30:00.000Z","providers":[{"id":"claude","auth_state":"signed_in","session_pct":42.5,"weekly_pct":61.0,"lanes":[]}]}
```

Each provider has nullable `session_pct` and `weekly_pct` values from 0 to 100, plus a `lanes` array for quota meters such as Antigravity. The ESP32 ignores unknown providers and invalid lines, allowing the protocol to grow without breaking older firmware.
