use chain_watcher_flasher_core::ChipFamily;

use crate::{
    generic_esp32dev_headless_profile, types::validate_flash_request, DetectRequest, DetectedChip,
    FlashBackend, FlashError, FlashRequest, FlashResult, FlashStage, PermissionState, ProgressSink,
    ProgressUpdate, ResetRequest, SerialDevice, UsbMetadata,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InjectedFailure {
    Detect,
    Write,
    Verify,
    Reset,
}

#[derive(Debug, Clone)]
pub struct MockFlashBackend {
    devices: Vec<SerialDevice>,
    failure: Option<InjectedFailure>,
    operation_counts: MockOperationCounts,
    session_open: bool,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct MockOperationCounts {
    pub erase: u32,
    pub write: u32,
    pub reset: u32,
    pub close_session: u32,
}

impl Default for MockFlashBackend {
    fn default() -> Self {
        Self {
            devices: vec![SerialDevice {
                path: "/dev/ttyCHAINWATCHER0".to_owned(),
                usb: Some(UsbMetadata {
                    vendor_id: 0x10c4,
                    product_id: 0xea60,
                    manufacturer: Some("Synthetic USB bridge".to_owned()),
                    product: Some("Chain Watcher mock ESP32".to_owned()),
                    serial_number: Some("SYNTHETIC-0001".to_owned()),
                }),
                permission: PermissionState::Accessible,
            }],
            failure: None,
            operation_counts: MockOperationCounts::default(),
            session_open: false,
        }
    }
}

impl MockFlashBackend {
    pub fn with_failure(failure: InjectedFailure) -> Self {
        Self {
            failure: Some(failure),
            ..Self::default()
        }
    }

    pub fn with_devices(devices: Vec<SerialDevice>) -> Self {
        Self {
            devices,
            ..Self::default()
        }
    }

    pub const fn operation_counts(&self) -> MockOperationCounts {
        self.operation_counts
    }

    pub const fn session_is_open(&self) -> bool {
        self.session_open
    }

    fn maybe_fail(&self, failure: InjectedFailure, stage: FlashStage) -> Result<(), FlashError> {
        if self.failure == Some(failure) {
            Err(FlashError::InjectedFailure(stage))
        } else {
            Ok(())
        }
    }
}

impl FlashBackend for MockFlashBackend {
    fn backend_name(&self) -> &'static str {
        "mock"
    }

    fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError> {
        Ok(self.devices.clone())
    }

    fn detect(&mut self, request: DetectRequest) -> Result<DetectedChip, FlashError> {
        self.maybe_fail(InjectedFailure::Detect, FlashStage::Detect)?;
        if !self
            .devices
            .iter()
            .any(|item| item.path == request.port_path)
        {
            return Err(FlashError::PortUnavailable);
        }
        self.session_open = true;
        Ok(DetectedChip {
            port_path: request.port_path,
            chip_family: ChipFamily::Esp32,
            flash_size: generic_esp32dev_headless_profile().minimum_flash_size,
            revision: Some("mock-rev-1".to_owned()),
        })
    }

    fn flash(
        &mut self,
        request: FlashRequest,
        progress: &mut dyn ProgressSink,
    ) -> Result<FlashResult, FlashError> {
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::Validate,
            fraction: 0.0,
        });
        validate_flash_request(&request)?;
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::Validate,
            fraction: 1.0,
        });
        if progress.is_cancelled() {
            return Err(FlashError::CancelledBeforeDestructive);
        }
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::ErasePolicy,
            fraction: 1.0,
        });
        self.operation_counts.erase += 1;
        self.maybe_fail(InjectedFailure::Write, FlashStage::Write)?;
        self.operation_counts.write += 1;
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::Write,
            fraction: 0.5,
        });
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::Write,
            fraction: 1.0,
        });
        self.maybe_fail(InjectedFailure::Verify, FlashStage::Verify)?;
        if request.image.digest().sha256 != request.expected_sha256 {
            return Err(FlashError::Verify("mock digest mismatch".to_owned()));
        }
        progress.on_progress(ProgressUpdate {
            stage: FlashStage::Verify,
            fraction: 1.0,
        });
        Ok(FlashResult {
            bytes_written: request.expected_size,
            verified: true,
            image_sha256: request.expected_sha256,
        })
    }

    fn reset(&mut self, _request: ResetRequest) -> Result<(), FlashError> {
        self.operation_counts.reset += 1;
        self.maybe_fail(InjectedFailure::Reset, FlashStage::Reset)?;
        self.session_open = false;
        Ok(())
    }

    fn close_session(&mut self, _reset_device: bool) -> Result<(), FlashError> {
        self.operation_counts.close_session += 1;
        self.session_open = false;
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use chain_watcher_flasher_core::{
        Esp32FactoryImageError, LoadedArtifact, MAX_FIRMWARE_ARTIFACT_BYTES,
    };
    use md5::{Digest as _, Md5};
    use sha2::Sha256;

    use super::*;
    use crate::{FlashStage, InstallMode};

    #[derive(Default)]
    struct RecordingProgress {
        stages: Vec<FlashStage>,
        cancelled: bool,
    }

    impl ProgressSink for RecordingProgress {
        fn on_progress(&mut self, update: ProgressUpdate) {
            self.stages.push(update.stage);
        }

        fn is_cancelled(&self) -> bool {
            self.cancelled
        }
    }

    fn synthetic_factory_image() -> Vec<u8> {
        const BOOTLOADER_OFFSET: usize = 0x1000;
        const TABLE_OFFSET: usize = 0x8000;
        const APP_OFFSET: usize = 0x10000;
        const HEADER_LEN: usize = 24;
        const MD5_PREFIX: [u8; 16] = [
            0xeb, 0xeb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
            0xff, 0xff,
        ];
        let mut image = vec![0xff; APP_OFFSET + 128];
        for offset in [BOOTLOADER_OFFSET, APP_OFFSET] {
            image[offset..offset + HEADER_LEN].fill(0);
            image[offset] = 0xe9;
            image[offset + 1] = 1;
            image[offset + 2] = 2;
            image[offset + 3] = 0x20;
            image[offset + 23] = 1;
            let segment = offset + HEADER_LEN;
            image[segment..segment + 4].copy_from_slice(&0x3f40_0020_u32.to_le_bytes());
            image[segment + 4..segment + 8].copy_from_slice(&4_u32.to_le_bytes());
            image[segment + 8..segment + 12].copy_from_slice(&[1, 2, 3, 4]);
            image[segment + 12..offset + 47].fill(0);
            image[offset + 47] = 0xef ^ 1 ^ 2 ^ 3 ^ 4;
            let digest = Sha256::digest(&image[offset..offset + 48]);
            image[offset + 48..offset + 80].copy_from_slice(&digest);
        }
        let partitions: [(u8, u8, u32, u32, &[u8]); 5] = [
            (1, 2, 0x9000, 0x5000, b"nvs"),
            (1, 0, 0xe000, 0x2000, b"otadata"),
            (0, 0x10, APP_OFFSET as u32, 0x1f0000, b"app0"),
            (0, 0x11, 0x200000, 0x1f0000, b"app1"),
            (1, 2, 0x3f0000, 0x10000, b"appdata"),
        ];
        for (index, (partition_type, subtype, offset, size, label)) in
            partitions.into_iter().enumerate()
        {
            let start = TABLE_OFFSET + index * 32;
            let entry = &mut image[start..start + 32];
            entry.fill(0);
            entry[0..2].copy_from_slice(&0x50aa_u16.to_le_bytes());
            entry[2] = partition_type;
            entry[3] = subtype;
            entry[4..8].copy_from_slice(&offset.to_le_bytes());
            entry[8..12].copy_from_slice(&size.to_le_bytes());
            entry[12..12 + label.len()].copy_from_slice(label);
        }
        let entries_end = TABLE_OFFSET + 5 * 32;
        let digest = Md5::digest(&image[TABLE_OFFSET..entries_end]);
        let md5_entry = &mut image[entries_end..entries_end + 32];
        md5_entry[..16].copy_from_slice(&MD5_PREFIX);
        md5_entry[16..].copy_from_slice(&digest);
        image.truncate(APP_OFFSET + 80);
        image
    }

    fn request() -> FlashRequest {
        let image =
            LoadedArtifact::from_bytes(synthetic_factory_image(), MAX_FIRMWARE_ARTIFACT_BYTES)
                .unwrap();
        let digest = image.digest().clone();
        let profile = generic_esp32dev_headless_profile();
        FlashRequest {
            port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
            detected: DetectedChip {
                port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
                chip_family: ChipFamily::Esp32,
                flash_size: profile.minimum_flash_size,
                revision: None,
            },
            profile,
            image,
            expected_size: digest.size,
            expected_sha256: digest.sha256,
            offset: 0,
            install_mode: InstallMode::FactoryInstall,
            developer_image: true,
            destructive_confirmation: true,
        }
    }

    #[test]
    fn mock_backend_enumerates_detects_flashes_and_verifies() {
        let mut backend = MockFlashBackend::default();
        let devices = backend.enumerate().unwrap();
        let detected = backend
            .detect(DetectRequest {
                port_path: devices[0].path.clone(),
            })
            .unwrap();
        assert_eq!(detected.chip_family, ChipFamily::Esp32);
        let request = request();
        let expected_sha256 = request.expected_sha256.clone();
        let mut progress = RecordingProgress::default();
        let result = backend.flash(request, &mut progress).unwrap();
        assert!(result.verified);
        assert_eq!(result.image_sha256, expected_sha256);
        assert!(progress.stages.contains(&FlashStage::ErasePolicy));
        assert!(progress.stages.contains(&FlashStage::Verify));
        assert_eq!(backend.operation_counts().erase, 1);
        assert_eq!(backend.operation_counts().write, 1);
    }

    #[test]
    fn mock_backend_injects_each_operational_failure() {
        let stages = [
            (InjectedFailure::Detect, FlashStage::Detect),
            (InjectedFailure::Write, FlashStage::Write),
            (InjectedFailure::Verify, FlashStage::Verify),
            (InjectedFailure::Reset, FlashStage::Reset),
        ];
        for (failure, expected_stage) in stages {
            let mut backend = MockFlashBackend::with_failure(failure);
            let result = match failure {
                InjectedFailure::Detect => backend
                    .detect(DetectRequest {
                        port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
                    })
                    .map(|_| ()),
                InjectedFailure::Reset => backend.reset(ResetRequest {
                    port_path: "/dev/ttyCHAINWATCHER0".to_owned(),
                }),
                _ => {
                    let request = request();
                    backend
                        .flash(request, &mut RecordingProgress::default())
                        .map(|_| ())
                }
            };
            assert!(matches!(
                result,
                Err(FlashError::InjectedFailure(stage)) if stage == expected_stage
            ));
        }
    }

    #[test]
    fn cancellation_is_honored_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let request = request();
        let mut progress = RecordingProgress {
            cancelled: true,
            ..RecordingProgress::default()
        };
        assert!(matches!(
            backend.flash(request, &mut progress),
            Err(FlashError::CancelledBeforeDestructive)
        ));
    }

    #[test]
    fn rejects_profile_mismatch_and_missing_confirmation() {
        let mut backend = MockFlashBackend::default();
        let mut mismatch_request = request();
        mismatch_request.profile.chip_family = ChipFamily::Esp32s3;
        assert!(matches!(
            backend.flash(mismatch_request, &mut RecordingProgress::default()),
            Err(FlashError::ProfileChipMismatch { .. })
        ));

        let mut request = request();
        request.destructive_confirmation = false;
        assert!(matches!(
            backend.flash(request, &mut RecordingProgress::default()),
            Err(FlashError::DestructiveConfirmationRequired)
        ));
    }

    #[test]
    fn rejects_plain_app_image_before_erase_or_write() {
        let mut backend = MockFlashBackend::default();
        let mut request = request();
        let mut plain_app = vec![0xff; 0x11000];
        plain_app[0] = 0xe9;
        plain_app[1] = 3;
        plain_app[2] = 2;
        request.image = LoadedArtifact::from_bytes(plain_app, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        request.expected_size = request.image.digest().size;
        request.expected_sha256 = request.image.digest().sha256.clone();
        let mut progress = RecordingProgress::default();

        assert!(matches!(
            backend.flash(request, &mut progress),
            Err(FlashError::FactoryImage(
                Esp32FactoryImageError::BootloaderHeaderInvalid
            ))
        ));
        assert!(!progress.stages.contains(&FlashStage::ErasePolicy));
        assert!(!progress.stages.contains(&FlashStage::Write));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }

    #[test]
    fn rejects_truncated_segments_and_out_of_flash_partitions_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let mut truncated = request();
        let mut bytes = synthetic_factory_image();
        bytes.truncate(0x1000 + 24);
        truncated.image = LoadedArtifact::from_bytes(bytes, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        truncated.expected_size = truncated.image.digest().size;
        truncated.expected_sha256 = truncated.image.digest().sha256.clone();
        assert!(matches!(
            backend.flash(truncated, &mut RecordingProgress::default()),
            Err(FlashError::FactoryImage(
                Esp32FactoryImageError::SegmentHeaderMissing { .. }
            ))
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);

        let mut outside = request();
        let mut bytes = synthetic_factory_image();
        bytes[0x8000 + 8..0x8000 + 12].copy_from_slice(&0x400000_u32.to_le_bytes());
        let entries_end = 0x8000 + 5 * 32;
        let digest = Md5::digest(&bytes[0x8000..entries_end]);
        bytes[entries_end + 16..entries_end + 32].copy_from_slice(&digest);
        outside.image = LoadedArtifact::from_bytes(bytes, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        outside.expected_size = outside.image.digest().size;
        outside.expected_sha256 = outside.image.digest().sha256.clone();
        assert!(matches!(
            backend.flash(outside, &mut RecordingProgress::default()),
            Err(FlashError::FactoryImage(
                Esp32FactoryImageError::PartitionOutsideDetectedFlash { .. }
            ))
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }

    #[test]
    fn rejects_checksum_valid_unrelated_partition_layout_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let mut request = request();
        let mut bytes = synthetic_factory_image();
        bytes[0x8000 + 12] = b'x';
        let entries_end = 0x8000 + 5 * 32;
        let digest = Md5::digest(&bytes[0x8000..entries_end]);
        bytes[entries_end + 16..entries_end + 32].copy_from_slice(&digest);
        request.image = LoadedArtifact::from_bytes(bytes, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        request.expected_size = request.image.digest().size;
        request.expected_sha256 = request.image.digest().sha256.clone();

        assert!(matches!(
            backend.flash(request, &mut RecordingProgress::default()),
            Err(FlashError::FactoryImage(
                Esp32FactoryImageError::PartitionLayoutMismatch
            ))
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }

    #[test]
    fn rejects_wrong_profile_flash_mode_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let mut request = request();
        let mut bytes = synthetic_factory_image();
        bytes[0x1000 + 2] = 0;
        request.image = LoadedArtifact::from_bytes(bytes, MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        request.expected_size = request.image.digest().size;
        request.expected_sha256 = request.image.digest().sha256.clone();

        assert!(matches!(
            backend.flash(request, &mut RecordingProgress::default()),
            Err(FlashError::FactoryImage(
                Esp32FactoryImageError::ImageFlashSettingsMismatch { .. }
            ))
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }

    #[test]
    fn compatible_update_is_explicitly_unsupported_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let mut request = request();
        request.install_mode = InstallMode::CompatibleUpdate;
        assert!(matches!(
            backend.flash(request, &mut RecordingProgress::default()),
            Err(FlashError::CompatibleUpdateUnsupported)
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }

    #[test]
    fn rejects_espflash_padding_past_detected_flash_before_destructive_work() {
        let mut backend = MockFlashBackend::default();
        let mut request = request();
        request.developer_image = false;
        request.image =
            LoadedArtifact::from_bytes(vec![0x5a], MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        request.expected_size = request.image.digest().size;
        request.expected_sha256 = request.image.digest().sha256.clone();
        request.offset = request.detected.flash_size as u32 - 1;

        assert!(matches!(
            backend.flash(request, &mut RecordingProgress::default()),
            Err(FlashError::ImageOutsideFlash)
        ));
        assert_eq!(backend.operation_counts().erase, 0);
        assert_eq!(backend.operation_counts().write, 0);
    }
}
