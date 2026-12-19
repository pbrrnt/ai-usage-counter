use crate::AppState;
use std::io::Write;
use std::time::Duration;
use tauri::State;

pub fn list_ports() -> Result<Vec<String>, String> {
    let mut ports = serialport::available_ports()
        .map_err(|error| error.to_string())?
        .into_iter()
        .map(|port| port.port_name)
        .collect::<Vec<_>>();
    ports.sort();
    Ok(ports)
}

pub fn connect(state: &State<'_, AppState>, name: &str) -> Result<(), String> {
    let mut current = state
        .esp32_serial
        .lock()
        .map_err(|_| "Serial connection state is unavailable".to_string())?;

    // Settings can be reopened while the app keeps the serial handle alive.
    // Treat reconnecting to that same port as success instead of opening it
    // again and surfacing Windows' "Access is denied" error.
    if let Some(port) = current.as_ref() {
        let open_name = port.name().unwrap_or_else(|| "unknown port".to_string());
        if open_name == name {
            return Ok(());
        }
        return Err(format!("Already connected to {open_name}"));
    }

    let port = serialport::new(name, 115_200)
        .timeout(Duration::from_millis(500))
        .open()
        .map_err(|error| format!("Could not open {name}: {error}"))?;

    *current = Some(port);
    Ok(())
}

pub fn connected_port(state: &State<'_, AppState>) -> Result<Option<String>, String> {
    let current = state
        .esp32_serial
        .lock()
        .map_err(|_| "Serial connection state is unavailable".to_string())?;
    Ok(current.as_ref().and_then(|port| port.name()))
}

pub fn disconnect(state: &State<'_, AppState>) -> Result<(), String> {
    let mut current = state
        .esp32_serial
        .lock()
        .map_err(|_| "Serial connection state is unavailable".to_string())?;
    *current = None;
    Ok(())
}

pub fn send_usage(state: &State<'_, AppState>, payload: &str) -> Result<bool, String> {
    if payload.len() > 8_192 {
        return Err("ESP32 payload exceeds the 8 KB limit".to_string());
    }
    serde_json::from_str::<serde_json::Value>(payload)
        .map_err(|error| format!("Invalid usage JSON: {error}"))?;

    let mut current = state
        .esp32_serial
        .lock()
        .map_err(|_| "Serial connection state is unavailable".to_string())?;
    let Some(port) = current.as_mut() else {
        return Ok(false);
    };

    if let Err(error) = port
        .write_all(payload.as_bytes())
        .and_then(|_| port.write_all(b"\n"))
        .and_then(|_| port.flush())
    {
        *current = None;
        return Err(format!("Serial write failed; disconnected: {error}"));
    }
    Ok(true)
}
