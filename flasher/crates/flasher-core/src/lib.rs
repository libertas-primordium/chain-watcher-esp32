//! Trust and compatibility primitives for the Chain Watcher flasher.
//!
//! This crate deliberately has no GUI or serial-port dependencies. Stable
//! release mode must validate a typed manifest, its detached signature, and
//! every artifact before a backend is allowed to erase or write a device.

pub mod artifact;
pub mod manifest;
pub mod release;
pub mod support;

pub use artifact::{
    validate_esp32_merged_factory_image, validate_esp32_merged_factory_image_for_layout,
    ArtifactDigest, ArtifactError, Esp32FactoryImageError, Esp32FactoryImageLayout, LoadedArtifact,
    MAX_FIRMWARE_ARTIFACT_BYTES,
};
pub use manifest::{
    ChipFamily, CompatibilityRequest, ConfigSchemaCompatibility, FirmwareManifest, FirmwareProfile,
    FirmwareSegment, InstallKind, ManifestError, ReleaseChannel, SignatureAlgorithm,
    SignatureEncoding, SignatureMetadata, SignatureVerificationError, TrustedPublicKey,
    ValidatedManifest,
};
pub use support::{SupportErrorCategory, SupportErrorDetail, SupportReport, SupportReportInput};

/// Public project identifier accepted by schema version 1.
pub const PROJECT_ID: &str = "chain-watcher";
/// Only manifest schema currently implemented.
pub const MANIFEST_SCHEMA_VERSION: u32 = 1;
