//! Strict firmware-manifest parsing and trust policy.
//!
//! Version 1 signatures are detached. The signed byte representation is the
//! compact UTF-8 JSON produced by serializing the validated typed manifest.
//! Struct declaration order below defines key order; arrays retain manifest
//! order. The detached signature bytes are base64 and are not part of those
//! canonical bytes. This is intentionally narrower than a general JSON
//! canonicalization scheme and is stable for schema version 1.

use std::collections::HashSet;

use base64::{engine::general_purpose::STANDARD as BASE64_STANDARD, Engine as _};
use ed25519_dalek::{Signature, VerifyingKey};
use semver::Version;
use serde::{Deserialize, Deserializer, Serialize};
use thiserror::Error;

use crate::{MANIFEST_SCHEMA_VERSION, PROJECT_ID};

const MAX_PROFILES: usize = 64;
const MAX_SEGMENTS_PER_PROFILE: usize = 16;
const MAX_STRING: usize = 128;
const MAX_ARTIFACT_BYTES: u64 = 256 * 1024 * 1024;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct FirmwareManifest {
    pub schema_version: u32,
    pub project_id: String,
    pub release_version: String,
    pub channel: ReleaseChannel,
    pub build_revision: String,
    pub partition_layout_id: String,
    pub config_schema_compatibility: ConfigSchemaCompatibility,
    pub profiles: Vec<FirmwareProfile>,
    pub signature: SignatureMetadata,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ReleaseChannel {
    Stable,
    Beta,
    Development,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct ConfigSchemaCompatibility {
    pub min: u32,
    pub max: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct FirmwareProfile {
    pub id: String,
    pub display_name: String,
    pub chip_family: ChipFamily,
    pub minimum_flash_size: u64,
    pub segments: Vec<FirmwareSegment>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ChipFamily {
    Esp32,
    Esp32s2,
    Esp32s3,
    Esp32c2,
    Esp32c3,
    Esp32c6,
    Esp32h2,
}

impl ChipFamily {
    pub const fn as_str(self) -> &'static str {
        match self {
            Self::Esp32 => "esp32",
            Self::Esp32s2 => "esp32s2",
            Self::Esp32s3 => "esp32s3",
            Self::Esp32c2 => "esp32c2",
            Self::Esp32c3 => "esp32c3",
            Self::Esp32c6 => "esp32c6",
            Self::Esp32h2 => "esp32h2",
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct FirmwareSegment {
    pub artifact: String,
    #[serde(
        default,
        deserialize_with = "deserialize_optional_string_non_null",
        skip_serializing_if = "Option::is_none"
    )]
    pub download_url: Option<String>,
    pub offset: u32,
    pub size: u64,
    pub sha256: String,
}

fn deserialize_optional_string_non_null<'de, D>(deserializer: D) -> Result<Option<String>, D::Error>
where
    D: Deserializer<'de>,
{
    // `default` handles an absent property. If the property is present, require
    // a string so JSON null cannot normalize to the same signed bytes as absence.
    String::deserialize(deserializer).map(Some)
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
pub struct SignatureMetadata {
    pub algorithm: SignatureAlgorithm,
    pub key_id: String,
    pub encoding: SignatureEncoding,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SignatureAlgorithm {
    Ed25519,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SignatureEncoding {
    Base64,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ValidatedManifest(FirmwareManifest);

impl ValidatedManifest {
    pub fn parse(bytes: &[u8]) -> Result<Self, ManifestError> {
        if bytes.len() > 256 * 1024 {
            return Err(ManifestError::ManifestTooLarge);
        }
        let manifest: FirmwareManifest =
            serde_json::from_slice(bytes).map_err(ManifestError::Json)?;
        manifest.validate()?;
        Ok(Self(manifest))
    }

    pub fn manifest(&self) -> &FirmwareManifest {
        &self.0
    }

    pub fn canonical_bytes(&self) -> Result<Vec<u8>, ManifestError> {
        serde_json::to_vec(&self.0).map_err(ManifestError::CanonicalSerialization)
    }

    pub fn profile(&self, profile_id: &str) -> Result<&FirmwareProfile, ManifestError> {
        self.0
            .profiles
            .iter()
            .find(|profile| profile.id == profile_id)
            .ok_or_else(|| ManifestError::UnknownProfile(profile_id.to_owned()))
    }

    pub fn validate_compatibility(
        &self,
        request: &CompatibilityRequest<'_>,
    ) -> Result<&FirmwareProfile, ManifestError> {
        let profile = self.profile(request.profile_id)?;
        if profile.chip_family != request.detected_chip {
            return Err(ManifestError::ChipMismatch {
                expected: profile.chip_family.as_str(),
                detected: request.detected_chip.as_str(),
            });
        }
        if request.detected_flash_size < profile.minimum_flash_size {
            return Err(ManifestError::FlashTooSmall {
                required: profile.minimum_flash_size,
                detected: request.detected_flash_size,
            });
        }

        if request.install_kind == InstallKind::CompatibleUpdate {
            let current_partition = request
                .current_partition_layout
                .ok_or(ManifestError::CompatibilityStateRequired)?;
            let current_schema = request
                .current_config_schema
                .ok_or(ManifestError::CompatibilityStateRequired)?;
            if current_partition != self.0.partition_layout_id {
                return Err(ManifestError::PartitionLayoutMismatch);
            }
            let range = self.0.config_schema_compatibility;
            if !(range.min..=range.max).contains(&current_schema) {
                return Err(ManifestError::ConfigSchemaIncompatible {
                    current: current_schema,
                    min: range.min,
                    max: range.max,
                });
            }
        }

        Ok(profile)
    }

    pub fn verify_detached_signature(
        &self,
        encoded_signature: &str,
        trusted_keys: &[TrustedPublicKey],
    ) -> Result<(), SignatureVerificationError> {
        if encoded_signature.is_empty() {
            return Err(SignatureVerificationError::MissingSignature);
        }
        // A canonical padded Base64 encoding of a 64-byte Ed25519 signature is
        // exactly 88 ASCII bytes and ends in `==`. Reject all other lengths
        // before key lookup or any allocation proportional to attacker input.
        if encoded_signature.len() != 88 {
            return Err(SignatureVerificationError::InvalidLength);
        }
        if !encoded_signature.is_ascii() || !encoded_signature.ends_with("==") {
            return Err(SignatureVerificationError::InvalidEncoding);
        }
        let trusted = trusted_keys
            .iter()
            .find(|key| key.key_id == self.0.signature.key_id)
            .ok_or_else(|| {
                SignatureVerificationError::UntrustedKey(self.0.signature.key_id.clone())
            })?;
        // `base64` conservatively estimates 66 output bytes for an 88-byte
        // padded input, so keep that fixed-size slack on the stack.
        let mut decoded = [0_u8; 66];
        let decoded_len = BASE64_STANDARD
            .decode_slice(encoded_signature, &mut decoded)
            .map_err(|_| SignatureVerificationError::InvalidEncoding)?;
        if decoded_len != 64 {
            return Err(SignatureVerificationError::InvalidLength);
        }
        let mut raw = [0_u8; 64];
        raw.copy_from_slice(&decoded[..64]);
        let signature = Signature::from_bytes(&raw);
        let key = VerifyingKey::from_bytes(&trusted.key_bytes)
            .map_err(|_| SignatureVerificationError::InvalidPublicKey)?;
        let canonical = self
            .canonical_bytes()
            .map_err(|_| SignatureVerificationError::Canonicalization)?;
        key.verify_strict(&canonical, &signature)
            .map_err(|_| SignatureVerificationError::InvalidSignature)
    }
}

impl FirmwareManifest {
    fn validate(&self) -> Result<(), ManifestError> {
        if self.schema_version != MANIFEST_SCHEMA_VERSION {
            return Err(ManifestError::UnsupportedSchema(self.schema_version));
        }
        if self.project_id != PROJECT_ID {
            return Err(ManifestError::WrongProject);
        }
        if !(5..=64).contains(&self.release_version.len()) {
            return Err(ManifestError::InvalidVersion);
        }
        let version =
            Version::parse(&self.release_version).map_err(|_| ManifestError::InvalidVersion)?;
        if self.channel == ReleaseChannel::Stable && !version.pre.is_empty() {
            return Err(ManifestError::PrereleaseMarkedStable);
        }
        validate_revision(&self.build_revision)?;
        validate_slug("partition layout", &self.partition_layout_id)?;

        let config = self.config_schema_compatibility;
        if config.min == 0 || config.min > config.max || config.max > u16::MAX.into() {
            return Err(ManifestError::InvalidConfigSchemaRange);
        }
        if self.profiles.is_empty() || self.profiles.len() > MAX_PROFILES {
            return Err(ManifestError::InvalidProfileCount);
        }
        validate_slug("signing key", &self.signature.key_id)?;

        let mut profile_ids = HashSet::with_capacity(self.profiles.len());
        for profile in &self.profiles {
            validate_slug("profile", &profile.id)?;
            validate_display_name(&profile.display_name)?;
            if !profile_ids.insert(profile.id.as_str()) {
                return Err(ManifestError::DuplicateProfile(profile.id.clone()));
            }
            if !(1024 * 1024..=MAX_ARTIFACT_BYTES).contains(&profile.minimum_flash_size) {
                return Err(ManifestError::InvalidFlashSize(profile.id.clone()));
            }
            validate_segments(profile)?;
        }
        Ok(())
    }
}

fn validate_segments(profile: &FirmwareProfile) -> Result<(), ManifestError> {
    if profile.segments.is_empty() || profile.segments.len() > MAX_SEGMENTS_PER_PROFILE {
        return Err(ManifestError::InvalidSegmentCount(profile.id.clone()));
    }

    let mut ranges = Vec::with_capacity(profile.segments.len());
    for segment in &profile.segments {
        validate_artifact_name(&segment.artifact)?;
        if let Some(url) = segment.download_url.as_deref() {
            validate_download_url(url)?;
        }
        if segment.size == 0 || segment.size > MAX_ARTIFACT_BYTES {
            return Err(ManifestError::InvalidSegmentSize);
        }
        let end = u64::from(segment.offset)
            .checked_add(segment.size)
            .ok_or(ManifestError::SegmentRangeOverflow)?;
        if end > profile.minimum_flash_size {
            return Err(ManifestError::SegmentOutsideFlash);
        }
        validate_sha256(&segment.sha256)?;
        ranges.push((u64::from(segment.offset), end));
    }
    ranges.sort_unstable_by_key(|range| range.0);
    if ranges.windows(2).any(|pair| pair[0].1 > pair[1].0) {
        return Err(ManifestError::OverlappingSegments);
    }
    Ok(())
}

fn validate_slug(label: &'static str, value: &str) -> Result<(), ManifestError> {
    if value.is_empty()
        || value.len() > 64
        || !value
            .bytes()
            .all(|byte| byte.is_ascii_lowercase() || byte.is_ascii_digit() || byte == b'-')
        || value.starts_with('-')
        || value.ends_with('-')
    {
        return Err(ManifestError::InvalidIdentifier(label));
    }
    Ok(())
}

fn validate_display_name(value: &str) -> Result<(), ManifestError> {
    if value.is_empty()
        || value.len() > MAX_STRING
        || value
            .chars()
            .any(|character| character.is_control() || character == '\u{fffd}')
    {
        return Err(ManifestError::InvalidDisplayName);
    }
    Ok(())
}

fn validate_revision(value: &str) -> Result<(), ManifestError> {
    if value == "unknown" {
        return Ok(());
    }
    if !(7..=40).contains(&value.len())
        || !value
            .bytes()
            .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
    {
        return Err(ManifestError::InvalidBuildRevision);
    }
    Ok(())
}

fn validate_artifact_name(value: &str) -> Result<(), ManifestError> {
    let starts_with_alphanumeric = value
        .bytes()
        .next()
        .is_some_and(|byte| byte.is_ascii_alphanumeric());
    if value.is_empty()
        || value.len() > MAX_STRING
        || !starts_with_alphanumeric
        || value.contains("..")
        || value.contains('/')
        || value.contains('\\')
        || !value
            .bytes()
            .all(|byte| byte.is_ascii_alphanumeric() || matches!(byte, b'.' | b'-' | b'_'))
    {
        return Err(ManifestError::InvalidArtifactName);
    }
    Ok(())
}

fn validate_download_url(value: &str) -> Result<(), ManifestError> {
    if !(12..=2048).contains(&value.len()) {
        return Err(ManifestError::InvalidDownloadUrl);
    }
    let url = reqwest::Url::parse(value).map_err(|_| ManifestError::InvalidDownloadUrl)?;
    if url.scheme() != "https"
        || !url.username().is_empty()
        || url.password().is_some()
        || url.host_str().is_none()
        || url.fragment().is_some()
    {
        return Err(ManifestError::InvalidDownloadUrl);
    }
    Ok(())
}

fn validate_sha256(value: &str) -> Result<(), ManifestError> {
    if value.len() != 64
        || !value
            .bytes()
            .all(|byte| byte.is_ascii_digit() || (b'a'..=b'f').contains(&byte))
    {
        return Err(ManifestError::InvalidSha256);
    }
    Ok(())
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum InstallKind {
    FactoryInstall,
    CompatibleUpdate,
}

#[derive(Debug, Clone, Copy)]
pub struct CompatibilityRequest<'a> {
    pub profile_id: &'a str,
    pub detected_chip: ChipFamily,
    pub detected_flash_size: u64,
    pub install_kind: InstallKind,
    pub current_partition_layout: Option<&'a str>,
    pub current_config_schema: Option<u32>,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TrustedPublicKey {
    pub key_id: String,
    pub key_bytes: [u8; 32],
}

#[derive(Debug, Error)]
pub enum ManifestError {
    #[error("manifest exceeds the 256 KiB limit")]
    ManifestTooLarge,
    #[error("invalid manifest JSON: {0}")]
    Json(serde_json::Error),
    #[error("manifest canonical serialization failed: {0}")]
    CanonicalSerialization(serde_json::Error),
    #[error("unsupported manifest schema {0}")]
    UnsupportedSchema(u32),
    #[error("manifest project identifier is not Chain Watcher")]
    WrongProject,
    #[error("releaseVersion is not valid semantic version syntax")]
    InvalidVersion,
    #[error("a stable manifest cannot contain a prerelease version")]
    PrereleaseMarkedStable,
    #[error("buildRevision must be 'unknown' or 7-40 lowercase hexadecimal characters")]
    InvalidBuildRevision,
    #[error("invalid {0} identifier")]
    InvalidIdentifier(&'static str),
    #[error("configuration schema compatibility range is invalid")]
    InvalidConfigSchemaRange,
    #[error("manifest must contain between 1 and {MAX_PROFILES} profiles")]
    InvalidProfileCount,
    #[error("duplicate profile id: {0}")]
    DuplicateProfile(String),
    #[error("profile display name is empty, too long, or contains control characters")]
    InvalidDisplayName,
    #[error("profile {0} has an unsupported minimum flash size")]
    InvalidFlashSize(String),
    #[error("profile {0} has an invalid segment count")]
    InvalidSegmentCount(String),
    #[error("artifact must be a bounded relative file name")]
    InvalidArtifactName,
    #[error("artifact download URL must be HTTPS without credentials or a fragment")]
    InvalidDownloadUrl,
    #[error("segment size is zero or exceeds the limit")]
    InvalidSegmentSize,
    #[error("segment offset plus size overflows")]
    SegmentRangeOverflow,
    #[error("segment extends beyond the profile minimum flash size")]
    SegmentOutsideFlash,
    #[error("SHA-256 must contain exactly 64 lowercase hexadecimal characters")]
    InvalidSha256,
    #[error("firmware segments overlap")]
    OverlappingSegments,
    #[error("unknown profile: {0}")]
    UnknownProfile(String),
    #[error("profile requires {expected}, but the connected chip is {detected}")]
    ChipMismatch {
        expected: &'static str,
        detected: &'static str,
    },
    #[error("profile requires {required} bytes of flash, but only {detected} were detected")]
    FlashTooSmall { required: u64, detected: u64 },
    #[error("current partition and configuration schema are required for compatible update")]
    CompatibilityStateRequired,
    #[error("partition layout differs; configuration preservation is unsafe")]
    PartitionLayoutMismatch,
    #[error("configuration schema {current} is outside supported range {min}..={max}")]
    ConfigSchemaIncompatible { current: u32, min: u32, max: u32 },
}

#[derive(Debug, Error, PartialEq, Eq)]
pub enum SignatureVerificationError {
    #[error("stable mode requires a detached signature")]
    MissingSignature,
    #[error("signing key is not trusted: {0}")]
    UntrustedKey(String),
    #[error("detached signature is not valid base64")]
    InvalidEncoding,
    #[error("Ed25519 signature must be exactly 64 bytes")]
    InvalidLength,
    #[error("embedded trusted public key is invalid")]
    InvalidPublicKey,
    #[error("manifest canonicalization failed")]
    Canonicalization,
    #[error("manifest signature verification failed")]
    InvalidSignature,
}

#[cfg(test)]
mod tests {
    use std::{fs, path::PathBuf};

    use base64::{engine::general_purpose::STANDARD as BASE64_STANDARD, Engine as _};
    use ed25519_dalek::{Signer, SigningKey};

    use super::*;

    fn valid_json() -> String {
        r#"{
          "schemaVersion": 1,
          "projectId": "chain-watcher",
          "releaseVersion": "0.1.0-alpha.1",
          "channel": "development",
          "buildRevision": "0123456789abcdef0123456789abcdef01234567",
          "partitionLayoutId": "prototype-4mb-v1",
          "configSchemaCompatibility": {"min": 1, "max": 1},
          "profiles": [{
            "id": "esp32dev-headless",
            "displayName": "Generic ESP32 development target (headless)",
            "chipFamily": "esp32",
            "minimumFlashSize": 4194304,
            "segments": [{
              "artifact": "chain-watcher-esp32dev-headless.factory.bin",
              "offset": 0,
              "size": 1024,
              "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
            }]
          }],
          "signature": {
            "algorithm": "ed25519",
            "keyId": "synthetic-test-key",
            "encoding": "base64"
          }
        }"#
        .to_owned()
    }

    fn fixture_directory() -> PathBuf {
        PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../fixtures/manifest")
    }

    fn read_fixture(name: &str) -> Vec<u8> {
        fs::read(fixture_directory().join(name))
            .unwrap_or_else(|error| panic!("could not read manifest fixture {name}: {error}"))
    }

    #[test]
    fn repository_manifest_fixtures_match_core_policy() {
        let valid = ValidatedManifest::parse(&read_fixture("valid_v1.json")).unwrap();
        assert_eq!(valid.manifest().project_id, PROJECT_ID);
        assert_eq!(valid.manifest().profiles[0].id, "esp32dev-headless");

        let expected_invalid = [
            "invalid_compatibility.json",
            "invalid_hash.json",
            "invalid_insecure_download_url.json",
            "invalid_missing_signature.json",
            "invalid_overlapping_segments.json",
            "invalid_project.json",
            "invalid_schema_version.json",
        ];
        let mut actual_invalid = fs::read_dir(fixture_directory())
            .unwrap()
            .map(|entry| entry.unwrap().file_name().to_string_lossy().into_owned())
            .filter(|name| name.starts_with("invalid_") && name.ends_with(".json"))
            .collect::<Vec<_>>();
        actual_invalid.sort();
        assert_eq!(actual_invalid, expected_invalid);

        for name in expected_invalid {
            let error = ValidatedManifest::parse(&read_fixture(name)).unwrap_err();
            let expected_error = match name {
                "invalid_compatibility.json" => {
                    matches!(&error, ManifestError::InvalidConfigSchemaRange)
                }
                "invalid_hash.json" => matches!(&error, ManifestError::InvalidSha256),
                "invalid_insecure_download_url.json" => {
                    matches!(&error, ManifestError::InvalidDownloadUrl)
                }
                "invalid_missing_signature.json" => matches!(&error, ManifestError::Json(_)),
                "invalid_overlapping_segments.json" => {
                    matches!(&error, ManifestError::OverlappingSegments)
                }
                "invalid_project.json" => matches!(&error, ManifestError::WrongProject),
                "invalid_schema_version.json" => {
                    matches!(&error, ManifestError::UnsupportedSchema(2))
                }
                _ => false,
            };
            assert!(
                expected_error,
                "fixture {name} was rejected by an unexpected policy: {error}"
            );
        }
    }

    #[test]
    fn parses_valid_manifest_and_normalizes_canonical_bytes() {
        let manifest = ValidatedManifest::parse(valid_json().as_bytes()).unwrap();
        let canonical = manifest.canonical_bytes().unwrap();
        assert!(!canonical.contains(&b'\n'));
        assert_eq!(manifest.manifest().profiles.len(), 1);
    }

    #[test]
    fn rejects_schema_project_version_and_unknown_fields() {
        let cases = [
            valid_json().replace("\"schemaVersion\": 1", "\"schemaVersion\": 2"),
            valid_json().replace("\"chain-watcher\"", "\"other-project\""),
            valid_json().replace("\"0.1.0-alpha.1\"", "\"not semver\""),
            valid_json().replace(
                "\"schemaVersion\": 1,",
                "\"schemaVersion\": 1, \"criticalFutureField\": true,",
            ),
        ];
        for case in cases {
            assert!(ValidatedManifest::parse(case.as_bytes()).is_err());
        }
    }

    #[test]
    fn rejects_unsafe_artifact_paths_urls_and_ranges() {
        let traversal = valid_json().replace(
            "chain-watcher-esp32dev-headless.factory.bin",
            "../firmware.bin",
        );
        assert!(matches!(
            ValidatedManifest::parse(traversal.as_bytes()),
            Err(ManifestError::InvalidArtifactName)
        ));

        let insecure_url = valid_json().replace(
            "\"offset\": 0,",
            "\"downloadUrl\":\"http://downloads.example.test/firmware.bin\",\"offset\":0,",
        );
        assert!(matches!(
            ValidatedManifest::parse(insecure_url.as_bytes()),
            Err(ManifestError::InvalidDownloadUrl)
        ));

        let null_url = valid_json().replace("\"offset\": 0,", "\"downloadUrl\":null,\"offset\":0,");
        assert!(matches!(
            ValidatedManifest::parse(null_url.as_bytes()),
            Err(ManifestError::Json(_))
        ));

        let outside_flash = valid_json().replace("\"size\": 1024", "\"size\": 4194305");
        assert!(matches!(
            ValidatedManifest::parse(outside_flash.as_bytes()),
            Err(ManifestError::SegmentOutsideFlash)
        ));
    }

    #[test]
    fn rejects_duplicate_profiles_and_overlapping_segments() {
        let duplicate = valid_json().replace(
            "\"profiles\": [{",
            "\"profiles\": [{\"id\":\"esp32dev-headless\",\"displayName\":\"Duplicate\",\"chipFamily\":\"esp32\",\"minimumFlashSize\":4194304,\"segments\":[{\"artifact\":\"a.bin\",\"offset\":0,\"size\":1,\"sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]},{",
        );
        assert!(matches!(
            ValidatedManifest::parse(duplicate.as_bytes()),
            Err(ManifestError::DuplicateProfile(_))
        ));

        let mut overlap: FirmwareManifest = serde_json::from_str(&valid_json()).unwrap();
        overlap.profiles[0].segments.push(FirmwareSegment {
            artifact: "second.bin".to_owned(),
            download_url: None,
            offset: 512,
            size: 1024,
            sha256: "b".repeat(64),
        });
        let overlap = serde_json::to_vec(&overlap).unwrap();
        assert!(matches!(
            ValidatedManifest::parse(&overlap),
            Err(ManifestError::OverlappingSegments)
        ));
    }

    #[test]
    fn verifies_valid_signature_and_rejects_invalid_or_missing_signature() {
        let manifest = ValidatedManifest::parse(valid_json().as_bytes()).unwrap();
        let signing = SigningKey::from_bytes(&[7_u8; 32]);
        let encoded = BASE64_STANDARD.encode(
            signing
                .sign(&manifest.canonical_bytes().unwrap())
                .to_bytes(),
        );
        let key = TrustedPublicKey {
            key_id: "synthetic-test-key".to_owned(),
            key_bytes: signing.verifying_key().to_bytes(),
        };
        assert_eq!(
            manifest.verify_detached_signature(&encoded, std::slice::from_ref(&key)),
            Ok(())
        );
        assert_eq!(
            manifest.verify_detached_signature("", std::slice::from_ref(&key)),
            Err(SignatureVerificationError::MissingSignature)
        );
        let wrong = SigningKey::from_bytes(&[8_u8; 32]);
        let bad =
            BASE64_STANDARD.encode(wrong.sign(&manifest.canonical_bytes().unwrap()).to_bytes());
        assert_eq!(
            manifest.verify_detached_signature(&bad, &[key]),
            Err(SignatureVerificationError::InvalidSignature)
        );
    }

    #[test]
    fn rejects_oversized_truncated_and_noncanonical_signatures_before_decode() {
        let manifest = ValidatedManifest::parse(valid_json().as_bytes()).unwrap();
        let key = TrustedPublicKey {
            key_id: "synthetic-test-key".to_owned(),
            key_bytes: SigningKey::from_bytes(&[7_u8; 32])
                .verifying_key()
                .to_bytes(),
        };

        assert_eq!(
            manifest
                .verify_detached_signature(&"A".repeat(1024 * 1024), std::slice::from_ref(&key),),
            Err(SignatureVerificationError::InvalidLength)
        );
        assert_eq!(
            manifest.verify_detached_signature(&"A".repeat(87), std::slice::from_ref(&key)),
            Err(SignatureVerificationError::InvalidLength)
        );
        let mut noncanonical = "A".repeat(88);
        noncanonical.replace_range(86..88, "A=");
        assert_eq!(
            manifest.verify_detached_signature(&noncanonical, &[key]),
            Err(SignatureVerificationError::InvalidEncoding)
        );
    }

    #[test]
    fn wrong_project_error_does_not_echo_untrusted_identifier() {
        let attacker_value = "attacker-controlled-project";
        let json = valid_json().replace("chain-watcher", attacker_value);
        let error = ValidatedManifest::parse(json.as_bytes()).unwrap_err();
        assert!(matches!(error, ManifestError::WrongProject));
        assert!(!error.to_string().contains(attacker_value));
    }

    #[test]
    fn enforces_chip_flash_and_update_compatibility() {
        let manifest = ValidatedManifest::parse(valid_json().as_bytes()).unwrap();
        let factory = CompatibilityRequest {
            profile_id: "esp32dev-headless",
            detected_chip: ChipFamily::Esp32s3,
            detected_flash_size: 4 * 1024 * 1024,
            install_kind: InstallKind::FactoryInstall,
            current_partition_layout: None,
            current_config_schema: None,
        };
        assert!(matches!(
            manifest.validate_compatibility(&factory),
            Err(ManifestError::ChipMismatch { .. })
        ));

        let update = CompatibilityRequest {
            detected_chip: ChipFamily::Esp32,
            install_kind: InstallKind::CompatibleUpdate,
            current_partition_layout: Some("different-layout"),
            current_config_schema: Some(1),
            ..factory
        };
        assert!(matches!(
            manifest.validate_compatibility(&update),
            Err(ManifestError::PartitionLayoutMismatch)
        ));

        let update = CompatibilityRequest {
            current_partition_layout: Some("prototype-4mb-v1"),
            current_config_schema: Some(2),
            ..update
        };
        assert!(matches!(
            manifest.validate_compatibility(&update),
            Err(ManifestError::ConfigSchemaIncompatible { .. })
        ));
    }
}
