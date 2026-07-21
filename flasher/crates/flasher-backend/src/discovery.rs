use std::{fs::OpenOptions, io, os::unix::fs::OpenOptionsExt};

use serialport::SerialPortType;

use crate::{FlashError, PermissionState, SerialDevice, UsbMetadata};

pub fn enumerate_serial_devices() -> Result<Vec<SerialDevice>, FlashError> {
    let ports = serialport::available_ports()
        .map_err(|error| FlashError::Enumeration(error.to_string()))?;
    let mut devices = ports
        .into_iter()
        .map(|port| {
            let usb = match port.port_type {
                SerialPortType::UsbPort(info) => Some(UsbMetadata {
                    vendor_id: info.vid,
                    product_id: info.pid,
                    manufacturer: info.manufacturer.map(bounded),
                    product: info.product.map(bounded),
                    serial_number: info.serial_number.map(bounded),
                }),
                _ => None,
            };
            let permission = permission_for_path(&port.port_name);
            SerialDevice {
                path: port.port_name,
                usb,
                permission,
            }
        })
        .collect::<Vec<_>>();
    devices.sort_by(|left, right| left.path.cmp(&right.path));
    Ok(devices)
}

fn permission_for_path(path: &str) -> PermissionState {
    match OpenOptions::new()
        .read(true)
        .write(true)
        .custom_flags(libc::O_NONBLOCK | libc::O_NOCTTY)
        .open(path)
    {
        Ok(_) => PermissionState::Accessible,
        Err(error) => classify_permission_error(&error),
    }
}

pub fn classify_permission_error(error: &io::Error) -> PermissionState {
    match error.raw_os_error() {
        Some(libc::EACCES | libc::EPERM) => PermissionState::PermissionDenied,
        Some(libc::EBUSY) => PermissionState::Busy,
        Some(libc::ENOENT | libc::ENODEV) => PermissionState::Unavailable,
        _ => PermissionState::Unknown,
    }
}

fn bounded(value: String) -> String {
    value
        .chars()
        .filter(|character| !character.is_control())
        .take(128)
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classifies_linux_permission_and_busy_errors() {
        assert_eq!(
            classify_permission_error(&io::Error::from_raw_os_error(libc::EACCES)),
            PermissionState::PermissionDenied
        );
        assert_eq!(
            classify_permission_error(&io::Error::from_raw_os_error(libc::EBUSY)),
            PermissionState::Busy
        );
        assert_eq!(
            classify_permission_error(&io::Error::from_raw_os_error(libc::ENODEV)),
            PermissionState::Unavailable
        );
    }
}
