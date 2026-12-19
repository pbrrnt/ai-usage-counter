# Project rules

Rules for anyone, human or AI (Codex, Claude Code), working in this repository.

## Layout: one copy of everything

| Path | What it is |
|---|---|
| `windows/` | The desktop app (Tauri: Rust + React). The only copy of its source. |
| `esp32/firmware/` | Firmware for the ESP32-2432S024 USB display (PlatformIO). |
| `esp32/PROTOCOL.md` | Serial messages between the two. Update both sides together. |
| `scripts/` | Build and push scripts. |
| `build/` | Installer output. Not in git. |

- Edit the app in `windows/`, in place. Never copy it to another folder to add a feature.
- Put new features for the display's PC side in `windows/`, not in `esp32/`.

## Installer: one file, overwritten

- Build only with `scripts/build-installer.ps1`. It always replaces `build/AI Usage Counter.msi`.
- Only the MSI. Installing the NSIS `.exe` over it registers the app in Windows twice.
- Never change `productName` or `identifier` in `tauri.conf.json`: they make a new
  installer update the installed app and keep its logins and settings.
- Bump the version only in `windows/package.json`, once per installer that is handed over.
- Never commit installers.

## Before committing

- App: `npm run build` in `windows/`, `cargo test --lib` in `windows/src-tauri/`.
- Firmware: `python -m platformio run` in `esp32/firmware/`.
- Never commit the Telegram token, cookies or other credentials. `telegram_config.txt`
  lives in the app's data folder, not here.
- Work on a branch, not on `main` or `pc-version`.

## Flashing the display

The app holds the COM port. Press Disconnect in Settings > ESP32 Display, or quit the
app, before `python -m platformio run --target upload`. Then press Connect or restart it.
