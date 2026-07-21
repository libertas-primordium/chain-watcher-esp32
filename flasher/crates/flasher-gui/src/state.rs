use std::path::Path;

use chain_watcher_flasher_backend::{
    generic_esp32dev_headless_profile, BoardProfile, DetectRequest, DetectedChip, FlashError,
    FlashRequest, FlashResult, FlashStage, InstallMode, ProgressUpdate, SerialDevice,
};
use chain_watcher_flasher_core::{
    validate_esp32_merged_factory_image_for_layout, LoadedArtifact, SupportErrorCategory,
    SupportErrorDetail, SupportReport, SupportReportInput, MAX_FIRMWARE_ARTIFACT_BYTES,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FlasherMode {
    VerifiedRelease,
    DeveloperImage,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeveloperGate {
    Disabled,
    AwaitingConfirmation,
    Enabled,
}

#[derive(Debug, Clone, PartialEq)]
pub enum OperationStatus {
    Idle,
    Working {
        stage: FlashStage,
        fraction: f32,
    },
    Succeeded {
        bytes_written: u64,
        image_sha256: String,
    },
    Failed(UserFacingError),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CloseDisposition {
    Allow,
    ConfirmCancellation,
    WaitForDestructiveCompletion,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct UserFacingError {
    pub summary: String,
    pub details: String,
    support_category: SupportErrorCategory,
    support_detail: SupportErrorDetail,
}

#[derive(Debug, Clone)]
pub struct GuiState {
    pub mode: FlasherMode,
    pub developer_gate: DeveloperGate,
    pub verified_release_available: bool,
    pub profile: BoardProfile,
    pub devices: Vec<SerialDevice>,
    pub selected_port: Option<String>,
    pub detected: Option<DetectedChip>,
    pub image_path: String,
    pub image_size: Option<u64>,
    pub image_sha256: Option<String>,
    pub image_app_offset: Option<u32>,
    pub factory_confirmed: bool,
    pub status: OperationStatus,
    pub support_report_path: String,
    selected_image: Option<LoadedArtifact>,
}

impl Default for GuiState {
    fn default() -> Self {
        Self {
            mode: FlasherMode::VerifiedRelease,
            developer_gate: DeveloperGate::Disabled,
            verified_release_available: false,
            profile: generic_esp32dev_headless_profile(),
            devices: Vec::new(),
            selected_port: None,
            detected: None,
            image_path: String::new(),
            image_size: None,
            image_sha256: None,
            image_app_offset: None,
            factory_confirmed: false,
            status: OperationStatus::Idle,
            support_report_path: "chain-watcher-support-report.json".to_owned(),
            selected_image: None,
        }
    }
}

impl GuiState {
    pub fn select_mode(&mut self, mode: FlasherMode) -> bool {
        if self.workflow_locked() {
            return false;
        }
        if self.mode == mode {
            return false;
        }
        self.mode = mode;
        self.detected = None;
        self.factory_confirmed = false;
        true
    }

    pub fn begin_developer_enable(&mut self) {
        if !self.workflow_locked() && self.developer_gate == DeveloperGate::Disabled {
            self.developer_gate = DeveloperGate::AwaitingConfirmation;
        }
    }

    pub fn confirm_developer_enable(&mut self, accepted: bool) {
        if !self.workflow_locked() && self.developer_gate == DeveloperGate::AwaitingConfirmation {
            self.developer_gate = if accepted {
                DeveloperGate::Enabled
            } else {
                DeveloperGate::Disabled
            };
        }
    }

    pub fn disable_developer_mode(&mut self) {
        if self.workflow_locked() {
            return;
        }
        self.developer_gate = DeveloperGate::Disabled;
        self.factory_confirmed = false;
    }

    pub fn apply_devices(&mut self, result: Result<Vec<SerialDevice>, FlashError>) -> bool {
        let mut session_invalidated = false;
        match result {
            Ok(devices) => {
                if self
                    .selected_port
                    .as_ref()
                    .is_some_and(|selected| !devices.iter().any(|item| &item.path == selected))
                {
                    self.selected_port = None;
                    self.detected = None;
                    session_invalidated = true;
                }
                if self.selected_port.is_none() {
                    self.selected_port = devices.first().map(|device| device.path.clone());
                }
                self.devices = devices;
            }
            Err(error) => self.set_error("Could not list serial devices", error),
        }
        session_invalidated
    }

    pub fn select_port(&mut self, port: Option<String>) -> bool {
        if self.workflow_locked() || self.selected_port == port {
            return false;
        }
        self.selected_port = port;
        self.detected = None;
        self.factory_confirmed = false;
        true
    }

    pub fn begin_detect(&mut self) -> Option<DetectRequest> {
        if self.workflow_locked() {
            return None;
        }
        let Some(port_path) = self.selected_port.clone() else {
            self.set_user_error(
                "Select a serial device first",
                "No serial device is selected.",
                SupportErrorCategory::Selection,
                SupportErrorDetail::SelectionRequired,
            );
            return None;
        };
        self.detected = None;
        self.status = OperationStatus::Working {
            stage: FlashStage::Detect,
            fraction: 0.0,
        };
        Some(DetectRequest { port_path })
    }

    /// Apply a detection result and report whether it remains accepted for the
    /// current selected port/profile. A false return tells the caller to close
    /// any backend session established by detection.
    pub fn finish_detect(&mut self, result: Result<DetectedChip, FlashError>) -> bool {
        self.detected = None;
        match result {
            Ok(detected) => {
                if self.selected_port.as_deref() != Some(detected.port_path.as_str()) {
                    self.set_error(
                        "Detected device no longer matches the selected port",
                        FlashError::DetectedPortMismatch,
                    );
                } else if detected.chip_family != self.profile.chip_family {
                    let error = FlashError::ProfileChipMismatch {
                        profile: self.profile.chip_family.as_str(),
                        detected: detected.chip_family.as_str(),
                    };
                    self.set_error("Detected chip does not match the profile", error);
                } else if detected.flash_size < self.profile.minimum_flash_size {
                    let error = FlashError::FlashTooSmall {
                        required: self.profile.minimum_flash_size,
                        detected: detected.flash_size,
                    };
                    self.set_error("Detected flash is too small", error);
                } else {
                    self.detected = Some(detected);
                    self.status = OperationStatus::Idle;
                    return true;
                }
            }
            Err(error) => self.set_error("Could not detect the ESP32", error),
        }
        false
    }

    pub fn invalidate_developer_image(&mut self) {
        if self.workflow_locked() {
            return;
        }
        self.clear_developer_image();
    }

    pub fn update_image_path(&mut self, path: String) -> bool {
        if self.workflow_locked() {
            return false;
        }
        self.image_path = path;
        self.clear_developer_image();
        true
    }

    pub fn set_factory_confirmed(&mut self, confirmed: bool) -> bool {
        if self.workflow_locked() {
            return false;
        }
        self.factory_confirmed = confirmed;
        true
    }

    fn clear_developer_image(&mut self) {
        self.selected_image = None;
        self.image_size = None;
        self.image_sha256 = None;
        self.image_app_offset = None;
    }

    pub fn select_developer_image(&mut self, path: impl AsRef<Path>) {
        if self.workflow_locked() {
            return;
        }
        let path = path.as_ref();
        self.image_path = path.to_string_lossy().into_owned();
        self.clear_developer_image();
        if path.extension().and_then(|value| value.to_str()) != Some("bin") {
            self.set_user_error(
                "Select a merged .bin firmware image",
                "Developer mode accepts only a local merged factory image with a .bin suffix.",
                SupportErrorCategory::Artifact,
                SupportErrorDetail::ImageExtensionRejected,
            );
            return;
        }

        let image = match LoadedArtifact::load(path, MAX_FIRMWARE_ARTIFACT_BYTES) {
            Ok(image) => image,
            Err(error) => {
                self.set_user_error(
                    "Could not read the selected image",
                    &error.to_string(),
                    SupportErrorCategory::Artifact,
                    SupportErrorDetail::ImageReadRejected,
                );
                return;
            }
        };
        let layout = match validate_esp32_merged_factory_image_for_layout(
            image.bytes(),
            self.profile.chip_family,
            self.profile.minimum_flash_size,
            &self.profile.partition_layout_id,
        ) {
            Ok(layout) => layout,
            Err(error) => {
                self.set_user_error(
                    "Selected file is not a merged ESP32 factory image",
                    &error.to_string(),
                    SupportErrorCategory::Artifact,
                    SupportErrorDetail::ImageStructureRejected,
                );
                return;
            }
        };

        let digest = image.digest().clone();
        self.image_size = Some(digest.size);
        self.image_sha256 = Some(digest.sha256);
        self.image_app_offset = Some(layout.app_offset);
        self.selected_image = Some(image);
        self.status = OperationStatus::Idle;
    }

    pub fn can_flash(&self) -> bool {
        let detection_is_current = self.detected.as_ref().is_some_and(|detected| {
            self.selected_port.as_deref() == Some(detected.port_path.as_str())
                && detected.chip_family == self.profile.chip_family
                && detected.flash_size >= self.profile.minimum_flash_size
        });
        self.mode == FlasherMode::DeveloperImage
            && self.developer_gate == DeveloperGate::Enabled
            && detection_is_current
            && self.selected_image.is_some()
            && self.factory_confirmed
            && !matches!(self.status, OperationStatus::Working { .. })
    }

    pub fn begin_developer_flash(&mut self) -> Option<FlashRequest> {
        if self.workflow_locked() {
            return None;
        }
        if !self.can_flash() {
            self.set_user_error(
                "Developer flash prerequisites are incomplete",
                "Enable Developer Mode, detect a compatible device, select a structurally valid merged ESP32 factory image, and confirm the factory erase warning.",
                SupportErrorCategory::Workflow,
                SupportErrorDetail::DeveloperPrerequisitesIncomplete,
            );
            return None;
        }
        let (Some(detected), Some(image)) = (self.detected.clone(), self.selected_image.clone())
        else {
            self.set_user_error(
                "Developer flash prerequisites changed",
                "Revalidate the device and firmware image before retrying.",
                SupportErrorCategory::Workflow,
                SupportErrorDetail::DeveloperPrerequisitesChanged,
            );
            return None;
        };
        let digest = image.digest().clone();
        let request = FlashRequest {
            port_path: detected.port_path.clone(),
            profile: self.profile.clone(),
            detected,
            image,
            expected_size: digest.size,
            expected_sha256: digest.sha256,
            offset: 0,
            install_mode: InstallMode::FactoryInstall,
            developer_image: true,
            destructive_confirmation: self.factory_confirmed,
        };
        self.status = OperationStatus::Working {
            stage: FlashStage::Validate,
            fraction: 0.0,
        };
        Some(request)
    }

    pub fn apply_progress(&mut self, update: ProgressUpdate) {
        self.status = OperationStatus::Working {
            stage: update.stage,
            fraction: update.fraction,
        };
    }

    pub fn finish_flash(
        &mut self,
        failed_stage: FlashStage,
        result: Result<FlashResult, FlashError>,
    ) {
        match result {
            Ok(result) => {
                self.status = OperationStatus::Succeeded {
                    bytes_written: result.bytes_written,
                    image_sha256: result.image_sha256,
                };
            }
            Err(error) => self.set_stage_error(failed_stage, error),
        }
    }

    pub fn worker_unavailable(&mut self) {
        self.set_user_error(
            "Background flasher worker is unavailable",
            "Restart the application before retrying.",
            SupportErrorCategory::Backend,
            SupportErrorDetail::WorkerUnavailable,
        );
    }

    pub fn worker_busy_rejected(&mut self) {
        self.set_user_error(
            "Another flasher operation is already active",
            "Wait for the current operation and session cleanup to finish before retrying.",
            SupportErrorCategory::Workflow,
            SupportErrorDetail::DeveloperPrerequisitesChanged,
        );
    }

    pub fn session_cleanup_failed(&mut self, error: FlashError) {
        self.set_error("Could not safely close the device session", error);
    }

    pub fn support_report(&self, backend_name: &str) -> SupportReport {
        let (stage, error_category, error_detail) = match &self.status {
            OperationStatus::Idle => ("idle", None, None),
            OperationStatus::Working { stage, .. } => (stage.label(), None, None),
            OperationStatus::Succeeded { .. } => ("complete", None, None),
            OperationStatus::Failed(error) => (
                "failed",
                Some(error.support_category),
                Some(error.support_detail),
            ),
        };
        SupportReport::from_input(SupportReportInput {
            app_version: env!("CARGO_PKG_VERSION"),
            backend: backend_name,
            mode: match self.mode {
                FlasherMode::VerifiedRelease => "verified-release",
                FlasherMode::DeveloperImage => "developer-image",
            },
            stage,
            profile_id: &self.profile.id,
            chip_family: self
                .detected
                .as_ref()
                .map(|detected| detected.chip_family.as_str()),
            permission_state: self
                .selected_device()
                .map(|device| device.permission.as_str()),
            error_category,
            error_detail,
        })
    }

    pub fn selected_device(&self) -> Option<&SerialDevice> {
        let selected = self.selected_port.as_deref()?;
        self.devices.iter().find(|device| device.path == selected)
    }

    pub fn workflow_locked(&self) -> bool {
        matches!(self.status, OperationStatus::Working { .. })
    }

    pub fn close_disposition(
        &self,
        worker_busy: bool,
        destructive_active: bool,
    ) -> CloseDisposition {
        if destructive_active {
            CloseDisposition::WaitForDestructiveCompletion
        } else if worker_busy || self.workflow_locked() {
            CloseDisposition::ConfirmCancellation
        } else {
            CloseDisposition::Allow
        }
    }

    fn set_user_error(
        &mut self,
        summary: &str,
        details: &str,
        support_category: SupportErrorCategory,
        support_detail: SupportErrorDetail,
    ) {
        self.status = OperationStatus::Failed(UserFacingError {
            summary: summary.to_owned(),
            details: details.to_owned(),
            support_category,
            support_detail,
        });
    }

    fn set_error(&mut self, summary: &str, error: FlashError) {
        let category = error_category(&error);
        let support_detail = support_detail(&error);
        self.set_user_error(summary, &error.to_string(), category, support_detail);
    }

    fn set_stage_error(&mut self, stage: FlashStage, error: FlashError) {
        let category = error_category(&error);
        let support_detail = support_detail(&error);
        self.set_user_error(
            &format!("{} stage failed", stage.label()),
            &error.to_string(),
            category,
            support_detail,
        );
    }
}

fn error_category(error: &FlashError) -> SupportErrorCategory {
    match error {
        FlashError::PermissionDenied | FlashError::PortBusy | FlashError::PortUnavailable => {
            SupportErrorCategory::SerialPermission
        }
        FlashError::Enumeration(_) | FlashError::Detection(_) => SupportErrorCategory::Detection,
        FlashError::Artifact(_) | FlashError::FactoryImage(_) => SupportErrorCategory::Artifact,
        FlashError::Erase(_) => SupportErrorCategory::Erase,
        FlashError::Write(_) => SupportErrorCategory::Write,
        FlashError::Verify(_) => SupportErrorCategory::Verify,
        FlashError::Reset(_) => SupportErrorCategory::Reset,
        FlashError::SessionCleanup(_) => SupportErrorCategory::Reset,
        FlashError::InjectedFailure(stage) => match stage {
            FlashStage::Detect => SupportErrorCategory::Detection,
            FlashStage::Write => SupportErrorCategory::Write,
            FlashStage::Verify => SupportErrorCategory::Verify,
            FlashStage::Reset => SupportErrorCategory::Reset,
            _ => SupportErrorCategory::Backend,
        },
        _ => SupportErrorCategory::Compatibility,
    }
}

fn support_detail(error: &FlashError) -> SupportErrorDetail {
    match error {
        FlashError::Enumeration(_) => SupportErrorDetail::SerialEnumerationFailed,
        FlashError::PermissionDenied => SupportErrorDetail::SerialPermissionDenied,
        FlashError::PortBusy => SupportErrorDetail::SerialBusy,
        FlashError::PortUnavailable => SupportErrorDetail::SerialUnavailable,
        FlashError::Detection(_) => SupportErrorDetail::DetectionFailed,
        FlashError::DetectedPortMismatch => SupportErrorDetail::DetectedPortMismatch,
        FlashError::ProfileChipMismatch { .. } => SupportErrorDetail::ProfileChipMismatch,
        FlashError::FlashTooSmall { .. } => SupportErrorDetail::FlashTooSmall,
        FlashError::ImageRangeOverflow | FlashError::ImageOutsideFlash => {
            SupportErrorDetail::ImageRangeInvalid
        }
        FlashError::DeveloperImageMustBeMergedFactory => {
            SupportErrorDetail::DeveloperImagePolicyRejected
        }
        FlashError::CompatibleUpdateUnsupported => SupportErrorDetail::DeveloperImagePolicyRejected,
        FlashError::DestructiveConfirmationRequired => {
            SupportErrorDetail::DestructiveConfirmationRequired
        }
        FlashError::CancelledBeforeDestructive => SupportErrorDetail::CancelledBeforeDestructive,
        FlashError::Artifact(_) => SupportErrorDetail::ArtifactValidationFailed,
        FlashError::FactoryImage(_) => SupportErrorDetail::ImageStructureRejected,
        FlashError::Erase(_) => SupportErrorDetail::EraseFailed,
        FlashError::Write(_) => SupportErrorDetail::WriteFailed,
        FlashError::Verify(_) => SupportErrorDetail::VerificationFailed,
        FlashError::Reset(_) => SupportErrorDetail::ResetFailed,
        FlashError::SessionCleanup(_) => SupportErrorDetail::ResetFailed,
        FlashError::BackendUnavailable => SupportErrorDetail::BackendUnavailable,
        FlashError::InjectedFailure(_) => SupportErrorDetail::BackendInjectedFailure,
    }
}

#[cfg(test)]
mod tests {
    use std::{fs, io::Write};

    use chain_watcher_flasher_backend::{FlashBackend, InjectedFailure, MockFlashBackend};
    use md5::{Digest as _, Md5};
    use sha2::Sha256;
    use tempfile::Builder;

    use super::*;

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

    fn prepared_state() -> (tempfile::NamedTempFile, GuiState, MockFlashBackend) {
        let mut image = Builder::new().suffix(".bin").tempfile().unwrap();
        image.write_all(&synthetic_factory_image()).unwrap();
        let mut state = GuiState::default();
        let mut backend = MockFlashBackend::default();
        state.select_mode(FlasherMode::DeveloperImage);
        state.begin_developer_enable();
        state.confirm_developer_enable(true);
        state.apply_devices(backend.enumerate());
        let request = state.begin_detect().unwrap();
        state.finish_detect(backend.detect(request));
        state.select_developer_image(image.path());
        state.factory_confirmed = true;
        (image, state, backend)
    }

    #[test]
    fn developer_mode_is_disabled_until_two_step_confirmation() {
        let mut state = GuiState::default();
        assert_eq!(state.developer_gate, DeveloperGate::Disabled);
        state.begin_developer_enable();
        assert_eq!(state.developer_gate, DeveloperGate::AwaitingConfirmation);
        state.confirm_developer_enable(false);
        assert_eq!(state.developer_gate, DeveloperGate::Disabled);
        state.begin_developer_enable();
        state.confirm_developer_enable(true);
        assert_eq!(state.developer_gate, DeveloperGate::Enabled);
    }

    #[test]
    fn developer_selection_rejects_plain_application_binary() {
        let mut image = Builder::new().suffix(".bin").tempfile().unwrap();
        let mut app_only = vec![0xff; 0x11000];
        app_only[0] = 0xe9;
        app_only[1] = 3;
        app_only[2] = 2;
        image.write_all(&app_only).unwrap();
        let mut state = GuiState::default();
        state.select_developer_image(image.path());
        assert!(state.image_sha256.is_none());
        assert!(matches!(
            &state.status,
            OperationStatus::Failed(error)
                if error.support_detail == SupportErrorDetail::ImageStructureRejected
        ));
    }

    #[test]
    fn selected_image_bytes_survive_path_replacement_without_toctou() {
        let (image, mut state, _backend) = prepared_state();
        let selected_hash = state.image_sha256.clone().unwrap();
        fs::write(image.path(), vec![0x5a; synthetic_factory_image().len()]).unwrap();
        let request = state.begin_developer_flash().unwrap();
        assert_eq!(request.image.digest().sha256, selected_hash);
        assert_ne!(
            request.image.digest().sha256,
            LoadedArtifact::load(image.path(), MAX_FIRMWARE_ARTIFACT_BYTES)
                .unwrap()
                .digest()
                .sha256
        );
    }

    #[test]
    fn mock_state_workflow_reaches_verified_success() {
        let (_image, mut state, mut backend) = prepared_state();
        let request = state.begin_developer_flash().unwrap();
        let mut progress = TestProgress::default();
        let result = backend.flash(request, &mut progress);
        if result.is_ok() {
            backend
                .reset(chain_watcher_flasher_backend::ResetRequest {
                    port_path: state.detected.as_ref().unwrap().port_path.clone(),
                })
                .unwrap();
        }
        state.finish_flash(FlashStage::Reset, result);
        assert!(matches!(
            state.status,
            OperationStatus::Succeeded {
                bytes_written,
                ref image_sha256,
            } if bytes_written > 0 && image_sha256.len() == 64
        ));
    }

    #[test]
    fn flash_action_stays_disabled_without_all_confirmations() {
        let (_image, mut state, _backend) = prepared_state();
        state.factory_confirmed = false;
        assert!(!state.can_flash());
        state.factory_confirmed = true;
        state.disable_developer_mode();
        assert!(!state.can_flash());
    }

    #[test]
    fn report_never_forwards_raw_backend_error_path_serial_or_url() {
        let mut state = GuiState::default();
        let raw = "write rejected for /home/example/private.bin on /dev/ttyUSB-secret at \
                   https://user:password@example.test/firmware";
        state.set_error("Write failed", FlashError::Write(raw.to_owned()));
        let json = state
            .support_report("espflash-library")
            .to_pretty_json()
            .unwrap();
        for forbidden in [
            "/home/example",
            "/dev/ttyUSB-secret",
            "example.test",
            "password",
            "private.bin",
        ] {
            assert!(!json.contains(forbidden));
        }
        assert!(json.contains("\"errorDetail\": \"write_failed\""));
    }

    #[test]
    fn backend_failure_maps_to_closed_support_classification() {
        let (_image, mut state, _) = prepared_state();
        let mut backend = MockFlashBackend::with_failure(InjectedFailure::Write);
        let request = state.begin_developer_flash().unwrap();
        let result = backend.flash(request, &mut TestProgress::default());
        state.finish_flash(FlashStage::Write, result);
        let report = state.support_report("mock");
        assert_eq!(report.error_detail, Some("backend_injected_failure"));
    }

    #[test]
    fn incompatible_or_stale_detection_never_enables_flash() {
        let (_image, mut state, _backend) = prepared_state();
        let selected_port = state.selected_port.clone().unwrap();

        assert!(!state.finish_detect(Ok(DetectedChip {
            port_path: selected_port.clone(),
            chip_family: chain_watcher_flasher_core::ChipFamily::Esp32s3,
            flash_size: 4 * 1024 * 1024,
            revision: None,
        })));
        assert!(state.detected.is_none());
        assert!(!state.can_flash());

        assert!(!state.finish_detect(Ok(DetectedChip {
            port_path: selected_port.clone(),
            chip_family: chain_watcher_flasher_core::ChipFamily::Esp32,
            flash_size: 2 * 1024 * 1024,
            revision: None,
        })));
        assert!(state.detected.is_none());
        assert!(!state.can_flash());

        state.detected = Some(DetectedChip {
            port_path: "/dev/ttyDIFFERENT".to_owned(),
            chip_family: chain_watcher_flasher_core::ChipFamily::Esp32,
            flash_size: 4 * 1024 * 1024,
            revision: None,
        });
        assert!(!state.can_flash());
    }

    #[test]
    fn workflow_mutations_are_rejected_while_an_operation_is_active() {
        let (_image, mut state, _backend) = prepared_state();
        let original_mode = state.mode;
        let original_port = state.selected_port.clone();
        let original_path = state.image_path.clone();
        state.status = OperationStatus::Working {
            stage: FlashStage::Write,
            fraction: 0.5,
        };

        assert!(!state.select_mode(FlasherMode::VerifiedRelease));
        assert!(!state.select_port(Some("/dev/ttyOTHER".to_owned())));
        assert!(!state.update_image_path("other.bin".to_owned()));
        assert!(!state.set_factory_confirmed(false));
        state.disable_developer_mode();

        assert_eq!(state.mode, original_mode);
        assert_eq!(state.selected_port, original_port);
        assert_eq!(state.image_path, original_path);
        assert_eq!(state.developer_gate, DeveloperGate::Enabled);
        assert!(state.factory_confirmed);
    }

    #[test]
    fn close_policy_distinguishes_safe_and_destructive_work() {
        let mut state = GuiState::default();
        assert_eq!(
            state.close_disposition(false, false),
            CloseDisposition::Allow
        );
        state.status = OperationStatus::Working {
            stage: FlashStage::Validate,
            fraction: 0.5,
        };
        assert_eq!(
            state.close_disposition(true, false),
            CloseDisposition::ConfirmCancellation
        );
        assert_eq!(
            state.close_disposition(true, true),
            CloseDisposition::WaitForDestructiveCompletion
        );
    }

    #[derive(Default)]
    struct TestProgress {
        updates: Vec<ProgressUpdate>,
    }

    impl chain_watcher_flasher_backend::ProgressSink for TestProgress {
        fn on_progress(&mut self, update: ProgressUpdate) {
            self.updates.push(update);
        }
    }
}
