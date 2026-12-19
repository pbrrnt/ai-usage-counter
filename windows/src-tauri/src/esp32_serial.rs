//! USB serial link to the optional ESP32 usage display (see esp32/PROTOCOL.md).
//!
//! A background thread finds the display by itself: it asks each USB-serial
//! port to identify itself and keeps the one running our firmware, so the COM
//! number doesn't matter and other serial devices are left alone.

use serialport::{ClearBuffer, SerialPort, SerialPortType};
use std::collections::HashMap;
use std::io::{Read, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Mutex, MutexGuard};
use std::time::{Duration, Instant};
use tauri::{AppHandle, Emitter, Manager};

const BAUD: u32 = 115_200;
const SCAN_EVERY: Duration = Duration::from_secs(5);
const RETRY_SILENT_PORT: Duration = Duration::from_secs(60);
/// Opening the port can reboot the board, so leave time for it to start.
const PROBE_TIMEOUT: Duration = Duration::from_secs(4);
const HELLO: &[u8] = b"{\"type\":\"hello\"}\n";
/// The hello reply, then two lines firmware from before the hello message
/// prints: its boot banner and its acknowledgement of any valid JSON line.
const SIGNATURES: [&str; 3] = ["AI_USAGE_DISPLAY", "AI usage display ready", "RX accepted"];
/// USB-serial chips found on ESP32 boards: CH340, CP210x, FTDI, Espressif.
const USB_VENDORS: [u16; 4] = [0x1A86, 0x10C4, 0x0403, 0x303A];

type Port = Box<dyn SerialPort>;

pub struct SerialBridge {
    port: Mutex<Option<Port>>,
    /// Held while opening or probing, so a manual connect waits for a running
    /// scan instead of failing with "Access is denied".
    opening: Mutex<()>,
    /// Off after a manual disconnect, which frees the port for flashing.
    auto: AtomicBool,
}

impl SerialBridge {
    pub fn new() -> Self {
        Self { port: Mutex::new(None), opening: Mutex::new(()), auto: AtomicBool::new(true) }
    }

    fn lock(&self) -> MutexGuard<'_, Option<Port>> {
        self.port.lock().unwrap_or_else(|e| e.into_inner())
    }

    fn lock_opening(&self) -> MutexGuard<'_, ()> {
        self.opening.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn connected_port(&self) -> Option<String> {
        self.lock().as_ref().and_then(|port| port.name())
    }

    /// Opens the port the user picked, without requiring it to identify itself.
    pub fn connect(&self, app: &AppHandle, name: &str) -> Result<(), String> {
        let _opening = self.lock_opening();
        if self.connected_port().as_deref() != Some(name) {
            *self.lock() = None;
            *self.lock() = Some(open(name).map_err(|e| format!("Could not open {name}: {e}"))?);
        }
        self.auto.store(true, Ordering::Relaxed);
        self.announce(app);
        Ok(())
    }

    pub fn disconnect(&self, app: &AppHandle) {
        self.auto.store(false, Ordering::Relaxed);
        let _opening = self.lock_opening();
        *self.lock() = None;
        self.announce(app);
    }

    /// Returns false when no display is connected.
    pub fn send(&self, app: &AppHandle, payload: &str) -> Result<bool, String> {
        if payload.len() > 8_192 {
            return Err("ESP32 payload exceeds the 8 KB limit".to_string());
        }
        let result = {
            let mut current = self.lock();
            let Some(port) = current.as_mut() else { return Ok(false) };
            // Nothing reads the display's log lines; don't let them pile up.
            let _ = port.clear(ClearBuffer::Input);
            let result = port
                .write_all(payload.as_bytes())
                .and_then(|_| port.write_all(b"\n"))
                .and_then(|_| port.flush());
            if result.is_err() {
                *current = None;
            }
            result
        };
        if let Err(e) = result {
            self.announce(app);
            return Err(format!("Serial write failed; disconnected: {e}"));
        }
        Ok(true)
    }

    fn announce(&self, app: &AppHandle) {
        let _ = app.emit("esp32-connection", self.connected_port());
    }

    /// One pass of the background scan. `silent` remembers ports that did not
    /// identify themselves, so they are not probed again on every pass.
    fn scan(&self, app: &AppHandle, silent: &mut HashMap<String, Instant>) {
        let Ok(ports) = serialport::available_ports() else { return };

        if let Some(name) = self.connected_port() {
            if !ports.iter().any(|p| p.port_name == name) {
                *self.lock() = None; // unplugged
                self.announce(app);
            }
            return;
        }

        silent.retain(|name, since| {
            since.elapsed() < RETRY_SILENT_PORT && ports.iter().any(|p| &p.port_name == name)
        });
        for info in ports {
            let name = info.port_name;
            let is_candidate = matches!(
                info.port_type,
                SerialPortType::UsbPort(ref usb) if USB_VENDORS.contains(&usb.vid)
            );
            if !is_candidate || silent.contains_key(&name) {
                continue;
            }
            let _opening = self.lock_opening();
            if !self.auto.load(Ordering::Relaxed) || self.connected_port().is_some() {
                return;
            }
            // A port that won't open is in use elsewhere: try it again next pass.
            let Ok(mut port) = open(&name) else { continue };
            if identify(&mut port) {
                *self.lock() = Some(port);
                self.announce(app);
                return;
            }
            silent.insert(name, Instant::now());
        }
    }
}

pub fn list_ports() -> Result<Vec<String>, String> {
    let mut ports: Vec<String> = serialport::available_ports()
        .map_err(|e| e.to_string())?
        .into_iter()
        .map(|port| port.port_name)
        .collect();
    ports.sort();
    Ok(ports)
}

pub fn start_auto_connect(app: AppHandle) {
    std::thread::spawn(move || {
        let mut silent = HashMap::new();
        loop {
            let state = app.state::<crate::AppState>();
            if state.esp32.auto.load(Ordering::Relaxed) {
                state.esp32.scan(&app, &mut silent);
            }
            std::thread::sleep(SCAN_EVERY);
        }
    });
}

fn open(name: &str) -> serialport::Result<Port> {
    serialport::new(name, BAUD).timeout(Duration::from_millis(500)).open()
}

fn identify(port: &mut Port) -> bool {
    let start = Instant::now();
    let mut next_hello = Duration::ZERO;
    let mut received = Vec::new();
    let mut buf = [0u8; 256];
    while start.elapsed() < PROBE_TIMEOUT {
        if start.elapsed() >= next_hello {
            if port.write_all(HELLO).is_err() {
                return false;
            }
            next_hello += Duration::from_secs(1);
        }
        match port.read(&mut buf) {
            Ok(n) => received.extend_from_slice(&buf[..n]),
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => {}
            Err(_) => return false,
        }
        if is_display(&received) {
            return true;
        }
    }
    false
}

fn is_display(received: &[u8]) -> bool {
    let text = String::from_utf8_lossy(received);
    SIGNATURES.iter().any(|signature| text.contains(signature))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn recognises_only_our_firmware() {
        assert!(is_display(b"\xff\x00boot noise\r\nAI_USAGE_DISPLAY 1\r\n"));
        assert!(is_display(b"RX accepted: 16 bytes\r\n"));
        assert!(!is_display(b"time clock ready\r\n"));
        assert!(!is_display(b""));
    }

    /// Needs the board on USB and the port free:
    /// cargo test --lib finds_attached_display -- --ignored --nocapture
    #[test]
    #[ignore]
    fn finds_attached_display() {
        let found = list_ports().unwrap().into_iter().find(|name| {
            open(name).map(|mut port| identify(&mut port)).unwrap_or(false)
        });
        println!("display on {found:?}");
        assert!(found.is_some());
    }
}
