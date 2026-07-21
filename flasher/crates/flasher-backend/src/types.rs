use chain_watcher_flasher_core::{
    artifact::{ArtifactError, Esp32FactoryImageError, LoadedArtifact},
    validate_esp32_merged_factory_image_for_layout, ChipFamily,
};
use serde::Serialize;
use thiserror::Error;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BoardProfile {
    pub id: String,
    pub display_name: String,
    pub chip_family: ChipFamily,
    pub minimum_flash_size: u64,
    pub partition_layout_id: String,
    pub manual_bootloader_guidance: String,
}

pub fn generic_esp32dev_headless_profile() -> BoardProfile {
    BoardProfile {
        id: "esp32dev-headless".to_owned(),
        display_name: "Generic ESP32 development target (headless)".to_owned(),
        chip_family: ChipFamily::Esp32,
        minimum_flash_size: 4 * 1024 * 1024,
        partition_layout_id: "prototype-4mb-v1".to_owned(),
        manual_bootloader_guidance:
            "If automatic entry fails, hold BOOT, tap RESET, then release BOOT.".to_owned(),
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SerialDevice {
    pub path: String,
    pub usb: Option<UsbMetadata>,
    pub permission: PermissionState,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct UsbMetadata {
    pub vendor_id: u16,
    pub product_id: u16,
    pub manufacturer: Option<String>,
    pub product: Option<String>,
    pub serial_number: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum PermissionState {
    Accessible,
    PermissionDenied,
    Busy,
    Unavailable,
    Unknown,
}

impl PermissionState {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::Accessible => "accessible",
            Self::PermissionDenied => "permission_denied",
            Self::Busy => "busy",
            Self::Unavailable => "unavailable",
            Self::Unknown => "unknown",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DetectRequest {
    pub port_path: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DetectedChip {
    pub port_path: String,
    pub chip_family: ChipFamily,
    pub flash_size: u64,
    pub revision: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InstallMode {
    FactoryInstall,
    CompatibleUpdate,
}

#[derive(Debug, Clone)]
pub struct FlashRequest {
    pub port_path: String,
    pub profile: BoardProfile,
    pub detected: DetectedChip,
    /// Immutable bytes loaded and hashed before the operation was scheduled.
    pub image: LoadedArtifact,
    pub expected_size: u64,
    pub expected_sha256: String,
    pub offset: u32,
    pub install_mode: InstallMode,
    pub developer_image: bool,
    pub destructive_confirmation: bool,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ResetRequest {
    pub port_path: String,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FlashResult {
    pub bytes_written: u64,
    pub verified: bool,
    /// SHA-256 of the immutable bytes actually passed to the backend.
    pub image_sha256: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum FlashStage {
    Detect,
    Validate,
    ErasePolicy,
    Write,
    Verify,
    Reset,
    Complete,
}

impl FlashStage {
    pub const fn label(self) -> &'static str {
        match self {
            Self::Detect => "Detect",
            Self::Validate => "Validate",
            Self::ErasePolicy => "Erase policy",
            Self::Write => "Write",
            Self::Verify => "Verify",
            Self::Reset => "Reset",
            Self::Complete => "Complete",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ProgressUpdate {
    pub stage: FlashStage,
    pub fraction: f32,
}

pub trait ProgressSink {
    fn on_progress(&mut self, update: ProgressUpdate);

    /// Cancellation is guaranteed only before erase/write. `espflash` 4.5
    /// does not expose an interruption-safe callback once a write has started.
    fn is_cancelled(&self) -> bool {
        false
    }
}

pub trait FlashBackend: Send {
    fn backend_name(&self) -> &'static str;
    fn enumerate(&self) -> Result<Vec<SerialDevice>, FlashError>;
    fn detect(&mut self, request: DetectRequest) -> Result<DetectedChip, FlashError>;
    fn flash(
        &mut self,
        request: FlashRequest,
        progress: &mut dyn ProgressSink,
    ) -> Result<FlashResult, FlashError>;
    fn reset(&mut self, request: ResetRequest) -> Result<(), FlashError>;

    /// Drop any cached detection/session state, optionally resetting a device
    /// that is already connected. This method must never erase or write flash.
    fn close_session(&mut self, _reset_device: bool) -> Result<(), FlashError> {
        Ok(())
    }
}

pub(crate) fn validate_flash_request(request: &FlashRequest) -> Result<(), FlashError> {
    if request.install_mode == InstallMode::CompatibleUpdate {
        return Err(FlashError::CompatibleUpdateUnsupported);
    }
    request
        .image
        .verify_expected(request.expected_size, &request.expected_sha256)?;
    if request.detected.port_path != request.port_path {
        return Err(FlashError::DetectedPortMismatch);
    }
    if request.detected.chip_family != request.profile.chip_family {
        return Err(FlashError::ProfileChipMismatch {
            profile: request.profile.chip_family.as_str(),
            detected: request.detected.chip_family.as_str(),
        });
    }
    if request.detected.flash_size < request.profile.minimum_flash_size {
        return Err(FlashError::FlashTooSmall {
            required: request.profile.minimum_flash_size,
            detected: request.detected.flash_size,
        });
    }
    // espflash pads binary writes to a four-byte boundary. Validate the bytes
    // the backend will actually transmit, not only the unpadded artifact.
    let padded_size = request
        .expected_size
        .checked_add(3)
        .map(|size| size & !3)
        .ok_or(FlashError::ImageRangeOverflow)?;
    let end = u64::from(request.offset)
        .checked_add(padded_size)
        .ok_or(FlashError::ImageRangeOverflow)?;
    if end > request.detected.flash_size {
        return Err(FlashError::ImageOutsideFlash);
    }
    if request.developer_image
        && (request.install_mode != InstallMode::FactoryInstall || request.offset != 0)
    {
        return Err(FlashError::DeveloperImageMustBeMergedFactory);
    }
    if request.developer_image {
        validate_esp32_merged_factory_image_for_layout(
            request.image.bytes(),
            request.detected.chip_family,
            request.detected.flash_size,
            &request.profile.partition_layout_id,
        )?;
    }
    if request.install_mode == InstallMode::FactoryInstall && !request.destructive_confirmation {
        return Err(FlashError::DestructiveConfirmationRequired);
    }
    Ok(())
}

#[derive(Debug, Error)]
pub enum FlashError {
    #[error("serial enumeration failed: {0}")]
    Enumeration(String),
    #[error("serial device permission denied; review group/udev guidance")]
    PermissionDenied,
    #[error("serial device is busy")]
    PortBusy,
    #[error("serial device is unavailable")]
    PortUnavailable,
    #[error("device detection failed: {0}")]
    Detection(String),
    #[error("detected device port does not match selected port")]
    DetectedPortMismatch,
    #[error("profile expects {profile}, but detected chip is {detected}")]
    ProfileChipMismatch {
        profile: &'static str,
        detected: &'static str,
    },
    #[error("profile requires {required} bytes of flash, detected {detected}")]
    FlashTooSmall { required: u64, detected: u64 },
    #[error("firmware offset plus size overflow")]
    ImageRangeOverflow,
    #[error("firmware image does not fit detected flash")]
    ImageOutsideFlash,
    #[error("developer mode accepts only a merged factory image at offset zero")]
    DeveloperImageMustBeMergedFactory,
    #[error("compatible update is unavailable in this prototype; use an explicitly confirmed factory install")]
    CompatibleUpdateUnsupported,
    #[error("factory erase/write requires deliberate confirmation")]
    DestructiveConfirmationRequired,
    #[error("operation was cancelled before the destructive stage")]
    CancelledBeforeDestructive,
    #[error("firmware artifact validation failed: {0}")]
    Artifact(#[from] ArtifactError),
    #[error("developer merged factory image validation failed: {0}")]
    FactoryImage(#[from] Esp32FactoryImageError),
    #[error("flash erase failed: {0}")]
    Erase(String),
    #[error("flash write failed: {0}")]
    Write(String),
    #[error("flash verification failed: {0}")]
    Verify(String),
    #[error("device reset failed: {0}")]
    Reset(String),
    #[error("device session cleanup failed: {0}")]
    SessionCleanup(String),
    #[error("real espflash support is unavailable in this build")]
    BackendUnavailable,
    #[error("mock backend injected a failure at {0:?}")]
    InjectedFailure(FlashStage),
}
