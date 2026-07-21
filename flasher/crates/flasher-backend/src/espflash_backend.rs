//! Real flashing implementation using the `espflash` Rust library.
//!
//! This module intentionally does not shell out to an `espflash` executable.

use chain_watcher_flasher_core::ChipFamily;
use espflash::{
    connection::{Connection, ResetAfterOperation, ResetBeforeOperation},
    flasher::Flasher,
    target::{Chip, ProgressCallbacks},
};
use md5::{Digest, Md5};
use serialport::{FlowControl, SerialPortType, UsbPortInfo};

use crate::{
    enumerate_serial_devices, types::validate_flash_request, DetectRequest, DetectedChip,
    FlashBackend, FlashError, FlashRequest, FlashResult, FlashStage, InstallMode, PermissionState,
    ProgressSink, ProgressUpdate, ResetRequest, SerialDevice,
};

pub struct EspflashBackend {
    session: Option<Session>,
    baud: u32,
}

struct Session {
    port_path: String,
    flasher: Flasher,
    detected: DetectedChip,
}

impl Default for EspflashBackend {
    fn default() -> Self {
        Self {
            session: None,
            baud: 460_800,
        }
    }
}

impl EspflashBackend {
    pub fn new() -> Self {
        Self::default()
    }

    fn connect(&self, port_path: &str) -> Result<Flasher, FlashError> {
        let port = serialport::available_ports()
            .map_err(|error| FlashError::Enumeration(error.to_string()))?
            .into_iter()
            .find(|port| port.port_name == port_path)
            .ok_or(FlashError::PortUnavailable)?;
        let usb = match port.port_type {
            SerialPortType::UsbPort(info) => info,
            _ => UsbPortInfo {
                vid: 0,
                pid: 0,
                serial_number: None,
                manufacturer: None,
                product: None,
            },
        };
        let native = serialport::new(port_path, 115_200)
            .flow_control(FlowControl::None)
            .open_native()
            .map_err(map_serial_error)?;
        let connection = Connection::new(
            native,
            usb,
            ResetAfterOperation::NoReset,
            ResetBeforeOperation::DefaultReset,
            self.baud,
        );
        match Flasher::try_connect(connection, true, false, false, None, Some(self.baud)) {
            Ok(flasher) => Ok(flasher),
            Err(failure) => {
                // `try_connect` returns ownership of the connection specifically
                // so a partial ROM/stub/SPI/baud failure can still be reset. A
                // plain `connect` call would discard this NoReset connection and
                // could strand the board before a Session exists.
                let (error, mut connection) = *failure;
                let primary = FlashError::Detection(error.to_string());
                match connection.reset() {
                    Ok(()) => Err(primary),
                    Err(reset_error) => Err(FlashError::Detection(format!(
                        "{primary}; device reset after connection failure also failed: {reset_error}"
                    ))),
                }
            }
        }
    }

    fn ensure_session(&mut self, request: &DetectedChip) -> Result<&mut Session, FlashError> {
        let matches = self
            .session
            .as_ref()
            .is_some_and(|session| session.port_path == request.port_path);
        if !matches {
            let detected = self.detect(DetectRequest {
                port_path: request.port_path.clone(),
            })?;
            if &detected != request {
                return Err(FlashError::DetectedPortMismatch);
            }
        }
        self.session.as_mut().ok_or(FlashError::PortUnavailable)
    }
}

impl FlashBackend for EspflashBackend {
    fn backend_name(&self) -> &'static str {
        "espflash-library"
    }

    fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
        enumerate_serial_devices()
    }

    fn detect(&mut self, request: DetectRequest) -> Result<DetectedChip, FlashError> {
        // A ROM-loader connection is detection state, not a reusable promise.
        // Always release/reset any previous session before opening the selected
        // port, including when the path text is unchanged.
        self.close_session(true)?;
        let permission = enumerate_serial_devices()?
            .into_iter()
            .find(|device| device.path == request.port_path)
            .map(|device| device.permission)
            .ok_or(FlashError::PortUnavailable)?;
        match permission {
            PermissionState::PermissionDenied => return Err(FlashError::PermissionDenied),
            PermissionState::Busy => return Err(FlashError::PortBusy),
            PermissionState::Unavailable => return Err(FlashError::PortUnavailable),
            PermissionState::Accessible | PermissionState::Unknown => {}
        }

        let mut flasher = self.connect(&request.port_path)?;
        let info = match flasher.device_info() {
            Ok(info) => info,
            Err(error) => {
                return Err(reset_after_detection_error(
                    &mut flasher,
                    FlashError::Detection(error.to_string()),
                ));
            }
        };
        let chip_family = match map_chip(info.chip) {
            Ok(chip_family) => chip_family,
            Err(error) => return Err(reset_after_detection_error(&mut flasher, error)),
        };
        let detected = DetectedChip {
            port_path: request.port_path.clone(),
            chip_family,
            flash_size: u64::from(info.flash_size.size()),
            revision: info
                .revision
                .map(|(major, minor)| format!("{major}.{minor}")),
        };
        self.session = Some(Session {
            port_path: request.port_path,
            flasher,
            detected: detected.clone(),
        });
        Ok(detected)
    }

    fn flash(
        &mut self,
        request: FlashRequest,
        progress: &mut dyn ProgressSink,
    ) -> Result<FlashResult, FlashError> {
        let result = (|| {
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Validate,
                fraction: 0.0,
            });
            validate_flash_request(&request)?;
            let image = request.image.bytes();
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Validate,
                fraction: 1.0,
            });
            if progress.is_cancelled() {
                return Err(FlashError::CancelledBeforeDestructive);
            }

            let session = self.ensure_session(&request.detected)?;
            if session.detected.chip_family != request.detected.chip_family
                || session.detected.flash_size != request.detected.flash_size
            {
                return Err(FlashError::DetectedPortMismatch);
            }
            // Session establishment may take long enough for the UI to request
            // cancellation. Re-check at the final boundary before erase/write.
            if progress.is_cancelled() {
                return Err(FlashError::CancelledBeforeDestructive);
            }
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::ErasePolicy,
                fraction: 0.0,
            });
            if request.install_mode == InstallMode::FactoryInstall {
                session
                    .flasher
                    .erase_flash()
                    .map_err(|error| FlashError::Erase(error.to_string()))?;
            }
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::ErasePolicy,
                fraction: 1.0,
            });

            let mut bridge = EspProgress {
                sink: progress,
                total_chunks: 0,
            };
            session
                .flasher
                .write_bin_to_flash(request.offset, image, &mut bridge)
                .map_err(|error| FlashError::Write(error.to_string()))?;

            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Verify,
                fraction: 0.0,
            });
            let local_md5 = u128::from_be_bytes(Md5::digest(image).into());
            let length = u32::try_from(image.len()).map_err(|_| {
                FlashError::Verify("image is too large for verification".to_owned())
            })?;
            let remote_md5 = session
                .flasher
                .checksum_md5(request.offset, length)
                .map_err(|error| FlashError::Verify(error.to_string()))?;
            if local_md5 != remote_md5 {
                return Err(FlashError::Verify(
                    "device checksum does not match selected image".to_owned(),
                ));
            }
            progress.on_progress(ProgressUpdate {
                stage: FlashStage::Verify,
                fraction: 1.0,
            });
            Ok(FlashResult {
                bytes_written: request.expected_size,
                verified: true,
                image_sha256: request.expected_sha256.clone(),
            })
        })();

        if result.is_err() {
            // Validation failure, cancellation, connection mismatch, and any
            // destructive-stage failure all invalidate cached ROM state.
            let _ = self.close_session(true);
        }
        result
    }

    fn reset(&mut self, request: ResetRequest) -> Result<(), FlashError> {
        let Some(mut session) = self.session.take() else {
            return Err(FlashError::PortUnavailable);
        };
        if session.port_path != request.port_path {
            return Err(FlashError::DetectedPortMismatch);
        }
        session
            .flasher
            .connection()
            .reset()
            .map_err(|error| FlashError::Reset(error.to_string()))
    }

    fn close_session(&mut self, reset_device: bool) -> Result<(), FlashError> {
        let Some(mut session) = self.session.take() else {
            return Ok(());
        };
        if reset_device {
            session
                .flasher
                .connection()
                .reset()
                .map_err(|error| FlashError::SessionCleanup(error.to_string()))?;
        }
        Ok(())
    }
}

struct EspProgress<'a> {
    sink: &'a mut dyn ProgressSink,
    total_chunks: usize,
}

impl ProgressCallbacks for EspProgress<'_> {
    fn init(&mut self, _address: u32, total: usize) {
        self.total_chunks = total;
        self.sink.on_progress(ProgressUpdate {
            stage: FlashStage::Write,
            fraction: 0.0,
        });
    }

    fn update(&mut self, current: usize) {
        self.sink.on_progress(ProgressUpdate {
            stage: FlashStage::Write,
            fraction: if self.total_chunks == 0 {
                0.0
            } else {
                (current as f32 / self.total_chunks as f32).clamp(0.0, 1.0)
            },
        });
    }

    fn verifying(&mut self) {
        self.sink.on_progress(ProgressUpdate {
            stage: FlashStage::Verify,
            fraction: 0.0,
        });
    }

    fn finish(&mut self, _skipped: bool) {
        self.sink.on_progress(ProgressUpdate {
            stage: FlashStage::Write,
            fraction: 1.0,
        });
    }
}

fn map_chip(chip: Chip) -> Result<ChipFamily, FlashError> {
    match chip {
        Chip::Esp32 => Ok(ChipFamily::Esp32),
        Chip::Esp32s2 => Ok(ChipFamily::Esp32s2),
        Chip::Esp32s3 => Ok(ChipFamily::Esp32s3),
        Chip::Esp32c2 => Ok(ChipFamily::Esp32c2),
        Chip::Esp32c3 => Ok(ChipFamily::Esp32c3),
        Chip::Esp32c6 => Ok(ChipFamily::Esp32c6),
        Chip::Esp32h2 => Ok(ChipFamily::Esp32h2),
        other => Err(FlashError::Detection(format!(
            "unsupported chip family detected: {other}"
        ))),
    }
}

fn reset_after_detection_error(flasher: &mut Flasher, error: FlashError) -> FlashError {
    match flasher.connection().reset() {
        Ok(()) => error,
        Err(reset_error) => FlashError::Detection(format!(
            "{error}; device reset after detection failure also failed: {reset_error}"
        )),
    }
}

fn map_serial_error(error: serialport::Error) -> FlashError {
    use serialport::ErrorKind;
    match error.kind() {
        ErrorKind::NoDevice => FlashError::PortUnavailable,
        ErrorKind::Io(std::io::ErrorKind::PermissionDenied) => FlashError::PermissionDenied,
        ErrorKind::Io(_) | ErrorKind::InvalidInput => FlashError::Detection(error.to_string()),
        _ => FlashError::Detection(error.to_string()),
    }
}

#[cfg(test)]
mod tests {
    use chain_watcher_flasher_core::{LoadedArtifact, MAX_FIRMWARE_ARTIFACT_BYTES};

    use super::*;
    use crate::generic_esp32dev_headless_profile;

    #[derive(Default)]
    struct NoProgress;

    impl ProgressSink for NoProgress {
        fn on_progress(&mut self, _update: ProgressUpdate) {}
    }

    #[test]
    fn compatible_update_is_rejected_before_real_backend_opens_a_port() {
        let image = LoadedArtifact::from_bytes(vec![0xe9], MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        let digest = image.digest().clone();
        let profile = generic_esp32dev_headless_profile();
        let request = FlashRequest {
            port_path: "/dev/this-port-must-not-be-opened".to_owned(),
            detected: DetectedChip {
                port_path: "/dev/this-port-must-not-be-opened".to_owned(),
                chip_family: ChipFamily::Esp32,
                flash_size: profile.minimum_flash_size,
                revision: None,
            },
            profile,
            image,
            expected_size: digest.size,
            expected_sha256: digest.sha256,
            offset: 0,
            install_mode: InstallMode::CompatibleUpdate,
            developer_image: false,
            destructive_confirmation: false,
        };

        let mut backend = EspflashBackend::new();
        assert!(matches!(
            backend.flash(request, &mut NoProgress),
            Err(FlashError::CompatibleUpdateUnsupported)
        ));
        assert!(backend.session.is_none());
    }
}
