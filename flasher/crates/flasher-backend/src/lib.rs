//! Project-owned flash backend interface.
//!
//! The GUI depends only on [`FlashBackend`]. The mock and real espflash
//! implementations share validation, progress, and error semantics.

mod discovery;
#[cfg(feature = "espflash-backend")]
mod espflash_backend;
mod mock;
mod types;

pub use discovery::{classify_permission_error, enumerate_serial_devices};
#[cfg(feature = "espflash-backend")]
pub use espflash_backend::EspflashBackend;
pub use mock::{InjectedFailure, MockFlashBackend, MockOperationCounts};
pub use types::{
    generic_esp32dev_headless_profile, BoardProfile, DetectRequest, DetectedChip, FlashBackend,
    FlashError, FlashRequest, FlashResult, FlashStage, InstallMode, PermissionState, ProgressSink,
    ProgressUpdate, ResetRequest, SerialDevice, UsbMetadata,
};
