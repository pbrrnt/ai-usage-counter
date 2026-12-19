# AI Usage Counter — Windows

Floating overlay ที่แสดง usage ของ Claude / Codex / Gemini / Antigravity บน Windows
สร้างด้วย [Tauri](https://tauri.app) (Rust + React)

> **branch นี้เป็นเวอร์ชัน Windows เท่านั้น** — เวอร์ชัน macOS (native Swift) อยู่บน branch `main`

## ติดตั้ง

ดาวน์โหลด `.msi` หรือ `.exe` จาก **[Releases](../../releases/latest)** แล้วดับเบิลคลิกติดตั้ง

## Build / พัฒนา

โค้ดทั้งหมดอยู่ในโฟลเดอร์ [`windows/`](./windows) — ดูวิธี build และรายละเอียดที่ [windows/README.md](./windows/README.md)

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build-installer.ps1
```

ได้ไฟล์ติดตั้งที่ `build/AI Usage Counter.msi` (เขียนทับไฟล์เดิมทุกครั้ง) — กติกาของโปรเจกต์อยู่ใน [AGENTS.md](./AGENTS.md)

## จอ ESP32 (ไม่บังคับ)

แสดง usage และเวลานับถอยหลังถึงรีเซ็ตบนจอ USB 2.4 นิ้ว — ดู [esp32/README.md](./esp32/README.md)
