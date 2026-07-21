use serde::Serialize;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SupportErrorCategory {
    Selection,
    Workflow,
    SerialPermission,
    Detection,
    Artifact,
    Compatibility,
    Erase,
    Write,
    Verify,
    Reset,
    Backend,
}

impl SupportErrorCategory {
    pub const fn as_code(self) -> &'static str {
        match self {
            Self::Selection => "selection",
            Self::Workflow => "workflow",
            Self::SerialPermission => "serial_permission",
            Self::Detection => "detection",
            Self::Artifact => "artifact",
            Self::Compatibility => "compatibility",
            Self::Erase => "erase",
            Self::Write => "write",
            Self::Verify => "verify",
            Self::Reset => "reset",
            Self::Backend => "backend",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SupportErrorDetail {
    SelectionRequired,
    DeveloperPrerequisitesIncomplete,
    DeveloperPrerequisitesChanged,
    ImageExtensionRejected,
    ImageReadRejected,
    ImageStructureRejected,
    SerialPermissionDenied,
    SerialBusy,
    SerialUnavailable,
    SerialEnumerationFailed,
    DetectionFailed,
    DetectedPortMismatch,
    ProfileChipMismatch,
    FlashTooSmall,
    ImageRangeInvalid,
    DeveloperImagePolicyRejected,
    DestructiveConfirmationRequired,
    CancelledBeforeDestructive,
    ArtifactValidationFailed,
    EraseFailed,
    WriteFailed,
    VerificationFailed,
    ResetFailed,
    BackendUnavailable,
    BackendInjectedFailure,
    WorkerUnavailable,
}

impl SupportErrorDetail {
    pub const fn as_code(self) -> &'static str {
        match self {
            Self::SelectionRequired => "selection_required",
            Self::DeveloperPrerequisitesIncomplete => "developer_prerequisites_incomplete",
            Self::DeveloperPrerequisitesChanged => "developer_prerequisites_changed",
            Self::ImageExtensionRejected => "image_extension_rejected",
            Self::ImageReadRejected => "image_read_rejected",
            Self::ImageStructureRejected => "image_structure_rejected",
            Self::SerialPermissionDenied => "serial_permission_denied",
            Self::SerialBusy => "serial_busy",
            Self::SerialUnavailable => "serial_unavailable",
            Self::SerialEnumerationFailed => "serial_enumeration_failed",
            Self::DetectionFailed => "detection_failed",
            Self::DetectedPortMismatch => "detected_port_mismatch",
            Self::ProfileChipMismatch => "profile_chip_mismatch",
            Self::FlashTooSmall => "flash_too_small",
            Self::ImageRangeInvalid => "image_range_invalid",
            Self::DeveloperImagePolicyRejected => "developer_image_policy_rejected",
            Self::DestructiveConfirmationRequired => "destructive_confirmation_required",
            Self::CancelledBeforeDestructive => "cancelled_before_destructive",
            Self::ArtifactValidationFailed => "artifact_validation_failed",
            Self::EraseFailed => "erase_failed",
            Self::WriteFailed => "write_failed",
            Self::VerificationFailed => "verification_failed",
            Self::ResetFailed => "reset_failed",
            Self::BackendUnavailable => "backend_unavailable",
            Self::BackendInjectedFailure => "backend_injected_failure",
            Self::WorkerUnavailable => "worker_unavailable",
        }
    }
}

#[derive(Debug, Clone)]
pub struct SupportReportInput<'a> {
    pub app_version: &'a str,
    pub backend: &'a str,
    pub mode: &'a str,
    pub stage: &'a str,
    pub profile_id: &'a str,
    pub chip_family: Option<&'a str>,
    pub permission_state: Option<&'a str>,
    pub error_category: Option<SupportErrorCategory>,
    /// Closed diagnostic classification only. Raw backend errors, serial
    /// paths, artifact paths, and URLs have no input field in this model.
    pub error_detail: Option<SupportErrorDetail>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct SupportReport {
    pub project: &'static str,
    pub app_version: String,
    pub platform: &'static str,
    pub backend: String,
    pub mode: String,
    pub stage: String,
    pub profile_id: String,
    pub chip_family: Option<String>,
    pub permission_state: Option<String>,
    pub error_category: Option<&'static str>,
    pub error_detail: Option<&'static str>,
    pub telemetry: &'static str,
}

impl SupportReport {
    pub fn from_input(input: SupportReportInput<'_>) -> Self {
        Self {
            project: "chain-watcher",
            app_version: bounded(input.app_version),
            platform: "linux",
            backend: bounded(input.backend),
            mode: bounded(input.mode),
            stage: bounded(input.stage),
            profile_id: bounded(input.profile_id),
            chip_family: input.chip_family.map(bounded),
            permission_state: input.permission_state.map(bounded),
            error_category: input.error_category.map(SupportErrorCategory::as_code),
            error_detail: input.error_detail.map(SupportErrorDetail::as_code),
            telemetry: "none",
        }
    }

    pub fn to_pretty_json(&self) -> Result<String, serde_json::Error> {
        serde_json::to_string_pretty(self)
    }
}

fn bounded(value: &str) -> String {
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
    fn support_report_accepts_only_classified_error_detail() {
        let report = SupportReport::from_input(SupportReportInput {
            app_version: "0.1.0-alpha.1",
            backend: "mock",
            mode: "developer",
            stage: "validate",
            profile_id: "esp32dev-headless",
            chip_family: Some("esp32"),
            permission_state: Some("accessible"),
            error_category: Some(SupportErrorCategory::Artifact),
            error_detail: Some(SupportErrorDetail::ImageStructureRejected),
        });
        let json = report.to_pretty_json().unwrap();
        assert!(json.contains("\"errorDetail\": \"image_structure_rejected\""));
        assert!(json.contains("\"telemetry\": \"none\""));
    }

    #[test]
    fn support_report_has_no_device_path_url_or_raw_error_field() {
        let report = SupportReport::from_input(SupportReportInput {
            app_version: "0.1.0-alpha.1",
            backend: "espflash-library",
            mode: "developer-image",
            stage: "write",
            profile_id: "esp32dev-headless",
            chip_family: Some("esp32"),
            permission_state: Some("permission_denied"),
            error_category: Some(SupportErrorCategory::Write),
            error_detail: Some(SupportErrorDetail::WriteFailed),
        });
        let json = report.to_pretty_json().unwrap();
        assert!(!json.contains("/dev/"));
        assert!(!json.contains("://"));
        assert!(!json.contains("/home/"));
        assert!(json.contains("\"errorDetail\": \"write_failed\""));
    }
}
