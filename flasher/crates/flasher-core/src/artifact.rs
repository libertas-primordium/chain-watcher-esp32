use std::{
    fmt,
    fs::File,
    io::{self, Read},
    path::Path,
    sync::Arc,
};

use md5::{Digest as Md5Digest, Md5};
use sha2::Sha256;
use thiserror::Error;

use crate::manifest::ChipFamily;

/// Hard ceiling for a firmware artifact retained by the desktop flasher.
///
/// A selected artifact is read once into a bounded immutable buffer. All
/// validation and the eventual backend write operate on these exact bytes, so
/// replacing the path after selection cannot change what is flashed.
pub const MAX_FIRMWARE_ARTIFACT_BYTES: u64 = 32 * 1024 * 1024;

const ESP_IMAGE_MAGIC: u8 = 0xe9;
const ESP_IMAGE_HEADER_LEN: usize = 24;
const ESP_SEGMENT_HEADER_LEN: usize = 8;
const ESP_CHECKSUM_INITIAL: u8 = 0xef;
const ESP_DIGEST_LEN: usize = 32;
const BOOTLOADER_OFFSET: usize = 0x1000;
const PARTITION_TABLE_OFFSET: usize = 0x8000;
const PARTITION_ENTRY_LEN: usize = 32;
const PARTITION_TABLE_MAX_LEN: usize = 0x1000;
const PARTITION_ENTRY_MAGIC: u16 = 0x50aa;
const PARTITION_MD5_MAGIC: u16 = 0xebeb;
const PARTITION_MD5_PREFIX: [u8; 16] = [
    0xeb, 0xeb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
];
const PARTITION_APP_TYPE: u8 = 0x00;
const APP_ALIGNMENT: u32 = 0x10000;
const MAX_IMAGE_SEGMENTS: u8 = 16;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ArtifactDigest {
    pub size: u64,
    pub sha256: String,
}

/// Immutable firmware bytes prepared before any destructive device operation.
#[derive(Clone)]
pub struct LoadedArtifact {
    bytes: Arc<[u8]>,
    digest: ArtifactDigest,
}

impl fmt::Debug for LoadedArtifact {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        formatter
            .debug_struct("LoadedArtifact")
            .field("digest", &self.digest)
            .finish_non_exhaustive()
    }
}

impl LoadedArtifact {
    pub fn load(path: &Path, maximum_size: u64) -> Result<Self, ArtifactError> {
        let file = File::open(path).map_err(ArtifactError::Open)?;
        let capacity = file
            .metadata()
            .map_err(ArtifactError::Metadata)?
            .len()
            .min(maximum_size);
        let capacity = usize::try_from(capacity).map_err(|_| ArtifactError::SizeOverflow)?;
        let read_limit = maximum_size
            .checked_add(1)
            .ok_or(ArtifactError::SizeOverflow)?;
        let mut reader = file.take(read_limit);
        let mut bytes = Vec::with_capacity(capacity);
        reader
            .read_to_end(&mut bytes)
            .map_err(ArtifactError::Read)?;
        Self::from_bytes(bytes, maximum_size)
    }

    pub fn from_bytes(bytes: Vec<u8>, maximum_size: u64) -> Result<Self, ArtifactError> {
        let size = u64::try_from(bytes.len()).map_err(|_| ArtifactError::SizeOverflow)?;
        if size == 0 {
            return Err(ArtifactError::Empty);
        }
        if size > maximum_size {
            return Err(ArtifactError::TooLarge {
                maximum: maximum_size,
                actual: size,
            });
        }
        let digest = digest_bytes(&bytes);
        Ok(Self {
            bytes: Arc::from(bytes),
            digest,
        })
    }

    pub fn bytes(&self) -> &[u8] {
        &self.bytes
    }

    pub fn digest(&self) -> &ArtifactDigest {
        &self.digest
    }

    pub fn verify_expected(
        &self,
        expected_size: u64,
        expected_sha256: &str,
    ) -> Result<(), ArtifactError> {
        if self.digest.size != expected_size {
            return Err(ArtifactError::SizeMismatch {
                expected: expected_size,
                actual: self.digest.size,
            });
        }
        if self.digest.sha256 != expected_sha256 {
            return Err(ArtifactError::Sha256Mismatch);
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Esp32FactoryImageLayout {
    pub app_offset: u32,
    pub partition_count: u8,
}

/// Validate an offset-zero ESP factory image against the selected target.
///
/// `espflash` exposes image construction but keeps its raw ESP image header
/// parser private. This deliberately narrow parser follows the documented
/// ESP image framing: a 24-byte header, bounded segment headers and bodies, the
/// XOR checksum at the padded 16-byte boundary, and the optional appended
/// SHA-256. It also validates the bounded ESP-IDF partition table, including
/// its MD5 record and end marker. No parsed length is used before checked range
/// validation.
pub fn validate_esp32_merged_factory_image(
    image: &[u8],
    expected_chip: ChipFamily,
    detected_flash_size: u64,
) -> Result<Esp32FactoryImageLayout, Esp32FactoryImageError> {
    validate_esp32_merged_factory_image_for_layout(
        image,
        expected_chip,
        detected_flash_size,
        "prototype-4mb-v1",
    )
}

pub fn validate_esp32_merged_factory_image_for_layout(
    image: &[u8],
    expected_chip: ChipFamily,
    detected_flash_size: u64,
    expected_partition_layout_id: &str,
) -> Result<Esp32FactoryImageLayout, Esp32FactoryImageError> {
    if detected_flash_size == 0 {
        return Err(Esp32FactoryImageError::DetectedFlashSizeInvalid);
    }
    let (expected_flash_mode, expected_flash_config) =
        partition_layout_flash_settings(expected_partition_layout_id)?;
    validate_esp_image(
        image,
        BOOTLOADER_OFFSET,
        PARTITION_TABLE_OFFSET,
        expected_chip,
        expected_flash_mode,
        expected_flash_config,
        ImageComponent::Bootloader,
    )?;

    let table_end = PARTITION_TABLE_OFFSET
        .checked_add(PARTITION_TABLE_MAX_LEN)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    if image.len() < PARTITION_TABLE_OFFSET + PARTITION_ENTRY_LEN {
        return Err(Esp32FactoryImageError::PartitionTableMissing);
    }

    let parse_end = image.len().min(table_end);
    let mut partitions = Vec::new();
    let mut partition_ranges = Vec::new();
    let mut app_offsets = Vec::new();
    let mut terminated = false;
    let mut md5_seen = false;
    let mut md5_hasher = Md5::new();
    let mut cursor = PARTITION_TABLE_OFFSET;
    while cursor + PARTITION_ENTRY_LEN <= parse_end {
        let entry = &image[cursor..cursor + PARTITION_ENTRY_LEN];
        let magic = u16::from_le_bytes([entry[0], entry[1]]);
        if entry.iter().all(|byte| *byte == 0xff) {
            if !md5_seen {
                return Err(Esp32FactoryImageError::PartitionMd5Missing);
            }
            terminated = true;
            break;
        }
        if magic == PARTITION_MD5_MAGIC {
            if md5_seen || entry[..16] != PARTITION_MD5_PREFIX {
                return Err(Esp32FactoryImageError::PartitionMd5RecordInvalid);
            }
            let computed = md5_hasher.clone().finalize();
            if computed[..] != entry[16..32] {
                return Err(Esp32FactoryImageError::PartitionMd5Mismatch);
            }
            md5_seen = true;
            cursor += PARTITION_ENTRY_LEN;
            continue;
        }
        if md5_seen {
            return Err(Esp32FactoryImageError::PartitionEntryAfterMd5);
        }
        if magic != PARTITION_ENTRY_MAGIC {
            return Err(Esp32FactoryImageError::PartitionEntryMagic);
        }

        let partition_type = entry[2];
        let subtype = entry[3];
        let offset = u32::from_le_bytes(entry[4..8].try_into().expect("fixed partition field"));
        let size = u32::from_le_bytes(entry[8..12].try_into().expect("fixed partition field"));
        let label: [u8; 16] = entry[12..28]
            .try_into()
            .expect("fixed partition label field");
        let flags = u32::from_le_bytes(entry[28..32].try_into().expect("fixed partition field"));
        if size == 0 {
            return Err(Esp32FactoryImageError::PartitionSize);
        }
        let end = u64::from(offset)
            .checked_add(u64::from(size))
            .ok_or(Esp32FactoryImageError::RangeOverflow)?;
        if offset < table_end as u32 {
            return Err(Esp32FactoryImageError::PartitionOverlapsImageMetadata);
        }
        if end > detected_flash_size {
            return Err(Esp32FactoryImageError::PartitionOutsideDetectedFlash {
                offset,
                size,
                detected_flash_size,
            });
        }
        if partition_type == PARTITION_APP_TYPE {
            if offset % APP_ALIGNMENT != 0 {
                return Err(Esp32FactoryImageError::AppPartitionAlignment);
            }
            if size < ESP_IMAGE_HEADER_LEN as u32 {
                return Err(Esp32FactoryImageError::PartitionSize);
            }
            app_offsets.push((offset, size));
        }
        partitions.push(ParsedPartition {
            partition_type,
            subtype,
            offset,
            size,
            label,
            flags,
        });
        partition_ranges.push((u64::from(offset), end));
        md5_hasher.update(entry);
        cursor += PARTITION_ENTRY_LEN;
    }

    if !terminated {
        return Err(Esp32FactoryImageError::PartitionTableUnterminated);
    }
    if partitions.is_empty() {
        return Err(Esp32FactoryImageError::PartitionTableEmpty);
    }
    if partitions.len() > u8::MAX as usize {
        return Err(Esp32FactoryImageError::PartitionCount);
    }

    partition_ranges.sort_unstable_by_key(|range| range.0);
    if partition_ranges
        .windows(2)
        .any(|pair| pair[0].1 > pair[1].0)
    {
        return Err(Esp32FactoryImageError::PartitionOverlap);
    }
    validate_partition_layout(expected_partition_layout_id, &partitions)?;

    let (app_offset, app_partition_size) = app_offsets
        .into_iter()
        .min_by_key(|(offset, _)| *offset)
        .ok_or(Esp32FactoryImageError::AppPartitionMissing)?;
    let app_offset_usize =
        usize::try_from(app_offset).map_err(|_| Esp32FactoryImageError::RangeOverflow)?;
    let app_partition_end = u64::from(app_offset)
        .checked_add(u64::from(app_partition_size))
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    let app_partition_end =
        usize::try_from(app_partition_end).map_err(|_| Esp32FactoryImageError::RangeOverflow)?;
    validate_esp_image(
        image,
        app_offset_usize,
        app_partition_end,
        expected_chip,
        expected_flash_mode,
        expected_flash_config,
        ImageComponent::Application,
    )?;

    Ok(Esp32FactoryImageLayout {
        app_offset,
        partition_count: partitions.len() as u8,
    })
}

fn partition_layout_flash_settings(
    expected_partition_layout_id: &str,
) -> Result<(u8, u8), Esp32FactoryImageError> {
    match expected_partition_layout_id {
        // Arduino-ESP32's generic esp32dev profile is DIO with a 4 MiB,
        // 40 MHz flash header. Raw merged-image flashing does not rewrite it.
        "prototype-4mb-v1" => Ok((2, 0x20)),
        _ => Err(Esp32FactoryImageError::UnsupportedPartitionLayout),
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct ParsedPartition {
    partition_type: u8,
    subtype: u8,
    offset: u32,
    size: u32,
    label: [u8; 16],
    flags: u32,
}

#[derive(Debug, Clone, Copy)]
struct ExpectedPartition {
    partition_type: u8,
    subtype: u8,
    offset: u32,
    size: u32,
    label: &'static [u8],
}

const PROTOTYPE_4MB_V1_PARTITIONS: [ExpectedPartition; 5] = [
    ExpectedPartition {
        partition_type: 1,
        subtype: 2,
        offset: 0x9000,
        size: 0x5000,
        label: b"nvs",
    },
    ExpectedPartition {
        partition_type: 1,
        subtype: 0,
        offset: 0xe000,
        size: 0x2000,
        label: b"otadata",
    },
    ExpectedPartition {
        partition_type: 0,
        subtype: 0x10,
        offset: 0x10000,
        size: 0x1f0000,
        label: b"app0",
    },
    ExpectedPartition {
        partition_type: 0,
        subtype: 0x11,
        offset: 0x200000,
        size: 0x1f0000,
        label: b"app1",
    },
    ExpectedPartition {
        partition_type: 1,
        subtype: 2,
        offset: 0x3f0000,
        size: 0x10000,
        label: b"appdata",
    },
];

fn validate_partition_layout(
    expected_partition_layout_id: &str,
    partitions: &[ParsedPartition],
) -> Result<(), Esp32FactoryImageError> {
    if expected_partition_layout_id != "prototype-4mb-v1" {
        return Err(Esp32FactoryImageError::UnsupportedPartitionLayout);
    }
    if partitions.len() != PROTOTYPE_4MB_V1_PARTITIONS.len() {
        return Err(Esp32FactoryImageError::PartitionLayoutMismatch);
    }
    for (actual, expected) in partitions.iter().zip(PROTOTYPE_4MB_V1_PARTITIONS.iter()) {
        let expected_label_matches = actual.label[..expected.label.len()] == *expected.label
            && actual.label[expected.label.len()..]
                .iter()
                .all(|byte| *byte == 0);
        if actual.partition_type != expected.partition_type
            || actual.subtype != expected.subtype
            || actual.offset != expected.offset
            || actual.size != expected.size
            || actual.flags != 0
            || !expected_label_matches
        {
            return Err(Esp32FactoryImageError::PartitionLayoutMismatch);
        }
    }
    Ok(())
}

fn validate_esp_image(
    image: &[u8],
    offset: usize,
    component_limit: usize,
    expected_chip: ChipFamily,
    expected_flash_mode: u8,
    expected_flash_config: u8,
    component: ImageComponent,
) -> Result<usize, Esp32FactoryImageError> {
    let end = offset
        .checked_add(ESP_IMAGE_HEADER_LEN)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    let Some(header) = image.get(offset..end) else {
        return Err(match component {
            ImageComponent::Bootloader => Esp32FactoryImageError::BootloaderHeaderMissing,
            ImageComponent::Application => Esp32FactoryImageError::AppHeaderMissing,
        });
    };
    if header[0] != ESP_IMAGE_MAGIC
        || !(1..=MAX_IMAGE_SEGMENTS).contains(&header[1])
        || header[2] > 3
        || header[23] > 1
    {
        return Err(match component {
            ImageComponent::Bootloader => Esp32FactoryImageError::BootloaderHeaderInvalid,
            ImageComponent::Application => Esp32FactoryImageError::AppHeaderInvalid,
        });
    }
    let actual_chip = u16::from_le_bytes([header[12], header[13]]);
    let expected_chip_id = esp_image_chip_id(expected_chip);
    if actual_chip != expected_chip_id {
        return Err(Esp32FactoryImageError::ImageChipMismatch {
            component,
            expected: expected_chip,
            actual_id: actual_chip,
        });
    }
    if header[2] != expected_flash_mode || header[3] != expected_flash_config {
        return Err(Esp32FactoryImageError::ImageFlashSettingsMismatch { component });
    }

    let mut cursor = end;
    let mut checksum = ESP_CHECKSUM_INITIAL;
    for segment_index in 0..header[1] {
        let segment_header_end = cursor
            .checked_add(ESP_SEGMENT_HEADER_LEN)
            .ok_or(Esp32FactoryImageError::RangeOverflow)?;
        if segment_header_end > component_limit {
            return Err(Esp32FactoryImageError::ImageExceedsComponentRange { component });
        }
        let Some(segment_header) = image.get(cursor..segment_header_end) else {
            return Err(Esp32FactoryImageError::SegmentHeaderMissing {
                component,
                segment_index,
            });
        };
        let load_address = u32::from_le_bytes(
            segment_header[0..4]
                .try_into()
                .expect("fixed ESP segment address"),
        );
        let segment_length = u32::from_le_bytes(
            segment_header[4..8]
                .try_into()
                .expect("fixed ESP segment length"),
        );
        if segment_length == 0 {
            return Err(Esp32FactoryImageError::SegmentLengthInvalid {
                component,
                segment_index,
            });
        }
        load_address.checked_add(segment_length).ok_or(
            Esp32FactoryImageError::SegmentAddressOverflow {
                component,
                segment_index,
            },
        )?;
        let segment_length =
            usize::try_from(segment_length).map_err(|_| Esp32FactoryImageError::RangeOverflow)?;
        let data_end = segment_header_end
            .checked_add(segment_length)
            .ok_or(Esp32FactoryImageError::RangeOverflow)?;
        if data_end > component_limit {
            return Err(Esp32FactoryImageError::ImageExceedsComponentRange { component });
        }
        let Some(data) = image.get(segment_header_end..data_end) else {
            return Err(Esp32FactoryImageError::SegmentDataMissing {
                component,
                segment_index,
            });
        };
        for byte in data {
            checksum ^= *byte;
        }
        cursor = data_end;
    }

    let relative_cursor = cursor
        .checked_sub(offset)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    let checksum_relative_end = relative_cursor
        .checked_add(1)
        .and_then(|value| value.checked_add(15))
        .map(|value| value & !15)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    let checksum_offset = offset
        .checked_add(checksum_relative_end - 1)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    if checksum_offset >= component_limit {
        return Err(Esp32FactoryImageError::ImageExceedsComponentRange { component });
    }
    let Some(padding_and_checksum) = image.get(cursor..=checksum_offset) else {
        return Err(Esp32FactoryImageError::ImageChecksumMissing { component });
    };
    let (padding, encoded_checksum) = padding_and_checksum.split_at(padding_and_checksum.len() - 1);
    if padding.iter().any(|byte| *byte != 0) {
        return Err(Esp32FactoryImageError::ImagePaddingInvalid { component });
    }
    if encoded_checksum[0] != checksum {
        return Err(Esp32FactoryImageError::ImageChecksumMismatch { component });
    }

    let image_end = checksum_offset
        .checked_add(1)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    if header[23] == 0 {
        return Ok(image_end);
    }
    let digest_end = image_end
        .checked_add(ESP_DIGEST_LEN)
        .ok_or(Esp32FactoryImageError::RangeOverflow)?;
    if digest_end > component_limit {
        return Err(Esp32FactoryImageError::ImageExceedsComponentRange { component });
    }
    let Some(encoded_digest) = image.get(image_end..digest_end) else {
        return Err(Esp32FactoryImageError::ImageDigestMissing { component });
    };
    let computed_digest = Sha256::digest(&image[offset..image_end]);
    if computed_digest[..] != *encoded_digest {
        return Err(Esp32FactoryImageError::ImageDigestMismatch { component });
    }
    Ok(digest_end)
}

const fn esp_image_chip_id(chip: ChipFamily) -> u16 {
    match chip {
        ChipFamily::Esp32 => 0,
        ChipFamily::Esp32s2 => 2,
        ChipFamily::Esp32s3 => 9,
        ChipFamily::Esp32c2 => 12,
        ChipFamily::Esp32c3 => 5,
        ChipFamily::Esp32c6 => 13,
        ChipFamily::Esp32h2 => 16,
    }
}

fn digest_bytes(bytes: &[u8]) -> ArtifactDigest {
    ArtifactDigest {
        size: bytes.len() as u64,
        sha256: hex::encode(Sha256::digest(bytes)),
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ImageComponent {
    Bootloader,
    Application,
}

impl fmt::Display for ImageComponent {
    fn fmt(&self, formatter: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Bootloader => formatter.write_str("bootloader"),
            Self::Application => formatter.write_str("application"),
        }
    }
}

#[derive(Debug, Error)]
pub enum ArtifactError {
    #[error("cannot open firmware artifact: {0}")]
    Open(io::Error),
    #[error("cannot inspect firmware artifact: {0}")]
    Metadata(io::Error),
    #[error("cannot read firmware artifact: {0}")]
    Read(io::Error),
    #[error("firmware artifact is empty")]
    Empty,
    #[error("firmware artifact size overflow")]
    SizeOverflow,
    #[error("firmware artifact exceeds the {maximum}-byte limit (got {actual})")]
    TooLarge { maximum: u64, actual: u64 },
    #[error("firmware artifact size mismatch: expected {expected}, got {actual}")]
    SizeMismatch { expected: u64, actual: u64 },
    #[error("firmware artifact SHA-256 mismatch")]
    Sha256Mismatch,
}

#[derive(Debug, Error, PartialEq, Eq)]
pub enum Esp32FactoryImageError {
    #[error("merged image does not contain a bootloader header at 0x1000")]
    BootloaderHeaderMissing,
    #[error("merged image has an invalid bootloader image header at 0x1000")]
    BootloaderHeaderInvalid,
    #[error("merged image does not contain a partition table at 0x8000")]
    PartitionTableMissing,
    #[error("partition table contains an invalid entry magic")]
    PartitionEntryMagic,
    #[error("partition table is empty")]
    PartitionTableEmpty,
    #[error("partition table has no terminator within its bounded region")]
    PartitionTableUnterminated,
    #[error("partition table is missing its MD5 record")]
    PartitionMd5Missing,
    #[error("partition table MD5 record is malformed or duplicated")]
    PartitionMd5RecordInvalid,
    #[error("partition table MD5 does not match its entries")]
    PartitionMd5Mismatch,
    #[error("partition table contains an entry after its MD5 record")]
    PartitionEntryAfterMd5,
    #[error("partition table contains too many entries")]
    PartitionCount,
    #[error("partition table contains a zero-size entry")]
    PartitionSize,
    #[error("partition ranges overlap")]
    PartitionOverlap,
    #[error("selected board profile uses an unsupported partition layout")]
    UnsupportedPartitionLayout,
    #[error("merged image partition table does not match the selected board profile layout")]
    PartitionLayoutMismatch,
    #[error("partition starts inside the bootloader/partition-table metadata region")]
    PartitionOverlapsImageMetadata,
    #[error(
        "partition at 0x{offset:x} with size 0x{size:x} exceeds detected flash size {detected_flash_size}"
    )]
    PartitionOutsideDetectedFlash {
        offset: u32,
        size: u32,
        detected_flash_size: u64,
    },
    #[error("detected flash size is invalid")]
    DetectedFlashSizeInvalid,
    #[error("partition range arithmetic overflow")]
    RangeOverflow,
    #[error("partition table does not declare an application partition")]
    AppPartitionMissing,
    #[error("application partition offset is not 64 KiB aligned")]
    AppPartitionAlignment,
    #[error("merged image does not reach the declared application offset")]
    AppHeaderMissing,
    #[error("merged image has an invalid application image header at the declared offset")]
    AppHeaderInvalid,
    #[error("{component} image targets chip id {actual_id}, not {expected:?}")]
    ImageChipMismatch {
        component: ImageComponent,
        expected: ChipFamily,
        actual_id: u16,
    },
    #[error(
        "{component} image flash mode/size/frequency does not match the selected board profile"
    )]
    ImageFlashSettingsMismatch { component: ImageComponent },
    #[error("{component} segment {segment_index} header is truncated")]
    SegmentHeaderMissing {
        component: ImageComponent,
        segment_index: u8,
    },
    #[error("{component} segment {segment_index} has zero length")]
    SegmentLengthInvalid {
        component: ImageComponent,
        segment_index: u8,
    },
    #[error("{component} segment {segment_index} load-address range overflows")]
    SegmentAddressOverflow {
        component: ImageComponent,
        segment_index: u8,
    },
    #[error("{component} segment {segment_index} body is truncated")]
    SegmentDataMissing {
        component: ImageComponent,
        segment_index: u8,
    },
    #[error("{component} image extends beyond its bounded flash region")]
    ImageExceedsComponentRange { component: ImageComponent },
    #[error("{component} image checksum is truncated")]
    ImageChecksumMissing { component: ImageComponent },
    #[error("{component} image checksum padding is not canonical")]
    ImagePaddingInvalid { component: ImageComponent },
    #[error("{component} image checksum does not match its segments")]
    ImageChecksumMismatch { component: ImageComponent },
    #[error("{component} image declares an appended digest but it is truncated")]
    ImageDigestMissing { component: ImageComponent },
    #[error("{component} image SHA-256 digest does not match")]
    ImageDigestMismatch { component: ImageComponent },
}

#[cfg(test)]
mod tests {
    use std::{fs, io::Write};

    use tempfile::NamedTempFile;

    use super::*;

    fn write_esp_image(image: &mut [u8], offset: usize, chip_id: u16) -> usize {
        let header = &mut image[offset..offset + ESP_IMAGE_HEADER_LEN];
        header.fill(0);
        header[0] = ESP_IMAGE_MAGIC;
        header[1] = 1;
        header[2] = 2;
        header[3] = 0x20;
        header[12..14].copy_from_slice(&chip_id.to_le_bytes());
        header[23] = 1;

        let segment_header = offset + ESP_IMAGE_HEADER_LEN;
        image[segment_header..segment_header + 4].copy_from_slice(&0x3f40_0020_u32.to_le_bytes());
        image[segment_header + 4..segment_header + 8].copy_from_slice(&4_u32.to_le_bytes());
        let data_start = segment_header + ESP_SEGMENT_HEADER_LEN;
        image[data_start..data_start + 4].copy_from_slice(&[1, 2, 3, 4]);
        let checksum_offset = offset + 47;
        image[data_start + 4..checksum_offset].fill(0);
        image[checksum_offset] = ESP_CHECKSUM_INITIAL ^ 1 ^ 2 ^ 3 ^ 4;
        let digest_start = checksum_offset + 1;
        let digest = Sha256::digest(&image[offset..digest_start]);
        image[digest_start..digest_start + ESP_DIGEST_LEN].copy_from_slice(&digest);
        digest_start + ESP_DIGEST_LEN
    }

    fn set_partition(
        image: &mut [u8],
        index: usize,
        partition_type: u8,
        subtype: u8,
        offset: u32,
        size: u32,
        label: &[u8],
    ) {
        let start = PARTITION_TABLE_OFFSET + index * PARTITION_ENTRY_LEN;
        let entry = &mut image[start..start + PARTITION_ENTRY_LEN];
        entry.fill(0);
        entry[0..2].copy_from_slice(&PARTITION_ENTRY_MAGIC.to_le_bytes());
        entry[2] = partition_type;
        entry[3] = subtype;
        entry[4..8].copy_from_slice(&offset.to_le_bytes());
        entry[8..12].copy_from_slice(&size.to_le_bytes());
        entry[12..12 + label.len()].copy_from_slice(label);
    }

    fn finalize_partition_table(image: &mut [u8], partition_count: usize) {
        let entries_start = PARTITION_TABLE_OFFSET;
        let entries_end = entries_start + partition_count * PARTITION_ENTRY_LEN;
        let digest = Md5::digest(&image[entries_start..entries_end]);
        let md5_entry = &mut image[entries_end..entries_end + PARTITION_ENTRY_LEN];
        md5_entry[..16].copy_from_slice(&PARTITION_MD5_PREFIX);
        md5_entry[16..].copy_from_slice(&digest);
        image[entries_end + PARTITION_ENTRY_LEN..entries_end + 2 * PARTITION_ENTRY_LEN].fill(0xff);
    }

    fn synthetic_factory_image() -> Vec<u8> {
        let app_offset = 0x10000;
        let mut image = vec![0xff; app_offset + 128];
        write_esp_image(&mut image, BOOTLOADER_OFFSET, 0);
        set_partition(&mut image, 0, 1, 2, 0x9000, 0x5000, b"nvs");
        set_partition(&mut image, 1, 1, 0, 0xe000, 0x2000, b"otadata");
        set_partition(
            &mut image,
            2,
            PARTITION_APP_TYPE,
            0x10,
            app_offset as u32,
            0x1f0000,
            b"app0",
        );
        set_partition(
            &mut image,
            3,
            PARTITION_APP_TYPE,
            0x11,
            0x200000,
            0x1f0000,
            b"app1",
        );
        set_partition(&mut image, 4, 1, 2, 0x3f0000, 0x10000, b"appdata");
        finalize_partition_table(&mut image, 5);
        let end = write_esp_image(&mut image, app_offset, 0);
        image.truncate(end);
        image
    }

    #[test]
    fn validates_bootloader_partition_table_and_declared_app() {
        let image = synthetic_factory_image();
        let layout =
            validate_esp32_merged_factory_image(&image, ChipFamily::Esp32, 4 * 1024 * 1024)
                .unwrap();
        assert_eq!(layout.app_offset, 0x10000);
        assert_eq!(layout.partition_count, 5);
    }

    #[test]
    fn rejects_plain_app_random_and_structurally_partial_images() {
        let mut app_only = vec![0xff; 0x11000];
        write_esp_image(&mut app_only, 0, 0);
        assert!(matches!(
            validate_esp32_merged_factory_image(&app_only, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::BootloaderHeaderInvalid)
        ));

        let random = vec![0x5a; 0x11000];
        assert!(
            validate_esp32_merged_factory_image(&random, ChipFamily::Esp32, 4 * 1024 * 1024)
                .is_err()
        );

        let mut missing_app = synthetic_factory_image();
        missing_app[0x10000] = 0;
        assert!(matches!(
            validate_esp32_merged_factory_image(&missing_app, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::AppHeaderInvalid)
        ));

        let mut missing_table = synthetic_factory_image();
        missing_table[PARTITION_TABLE_OFFSET] = 0;
        assert!(matches!(
            validate_esp32_merged_factory_image(&missing_table, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionEntryMagic)
        ));
    }

    #[test]
    fn rejects_malformed_partition_boundaries() {
        let mut overlap = synthetic_factory_image();
        overlap[PARTITION_TABLE_OFFSET + 8..PARTITION_TABLE_OFFSET + 12]
            .copy_from_slice(&0x10000_u32.to_le_bytes());
        finalize_partition_table(&mut overlap, 5);
        assert!(matches!(
            validate_esp32_merged_factory_image(&overlap, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionOverlap)
        ));

        let mut overflow = synthetic_factory_image();
        overflow[PARTITION_TABLE_OFFSET + 4..PARTITION_TABLE_OFFSET + 8]
            .copy_from_slice(&(u32::MAX - 7).to_le_bytes());
        overflow[PARTITION_TABLE_OFFSET + 8..PARTITION_TABLE_OFFSET + 12]
            .copy_from_slice(&16_u32.to_le_bytes());
        finalize_partition_table(&mut overflow, 5);
        assert!(matches!(
            validate_esp32_merged_factory_image(&overflow, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionOutsideDetectedFlash { .. })
        ));

        let mut misaligned = synthetic_factory_image();
        let app_entry = PARTITION_TABLE_OFFSET + 2 * PARTITION_ENTRY_LEN;
        misaligned[app_entry + 4..app_entry + 8].copy_from_slice(&0x11000_u32.to_le_bytes());
        finalize_partition_table(&mut misaligned, 5);
        assert!(matches!(
            validate_esp32_merged_factory_image(&misaligned, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::AppPartitionAlignment)
        ));

        let mut truncated = synthetic_factory_image();
        truncated.truncate(0x10000 + 10);
        assert!(matches!(
            validate_esp32_merged_factory_image(&truncated, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::AppHeaderMissing)
        ));

        let mut unterminated = synthetic_factory_image();
        for index in 2..(PARTITION_TABLE_MAX_LEN / PARTITION_ENTRY_LEN) {
            set_partition(
                &mut unterminated,
                index,
                1,
                0,
                0x400000 + (index as u32 * 0x1000),
                0x1000,
                b"x",
            );
        }
        assert!(matches!(
            validate_esp32_merged_factory_image(&unterminated, ChipFamily::Esp32, 32 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionTableUnterminated)
        ));
    }

    #[test]
    fn loaded_bytes_are_bounded_and_verified_without_reopening_path() {
        let original = synthetic_factory_image();
        let mut file = NamedTempFile::new().unwrap();
        file.write_all(&original).unwrap();
        let loaded = LoadedArtifact::load(file.path(), MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        let expected = loaded.digest().clone();

        fs::write(file.path(), vec![0x5a; original.len()]).unwrap();

        loaded
            .verify_expected(expected.size, &expected.sha256)
            .unwrap();
        validate_esp32_merged_factory_image(loaded.bytes(), ChipFamily::Esp32, 4 * 1024 * 1024)
            .unwrap();
        let replaced = LoadedArtifact::load(file.path(), MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        assert_ne!(loaded.digest().sha256, replaced.digest().sha256);
    }

    #[test]
    fn rejects_size_hash_and_maximum_mismatches() {
        let image = synthetic_factory_image();
        let loaded =
            LoadedArtifact::from_bytes(image.clone(), MAX_FIRMWARE_ARTIFACT_BYTES).unwrap();
        assert!(matches!(
            loaded.verify_expected(loaded.digest().size + 1, &loaded.digest().sha256),
            Err(ArtifactError::SizeMismatch { .. })
        ));
        assert!(matches!(
            loaded.verify_expected(loaded.digest().size, &"0".repeat(64)),
            Err(ArtifactError::Sha256Mismatch)
        ));
        assert!(matches!(
            LoadedArtifact::from_bytes(image, 10),
            Err(ArtifactError::TooLarge { .. })
        ));
    }

    #[test]
    fn rejects_header_only_truncated_and_corrupt_esp_images() {
        let mut header_only = synthetic_factory_image();
        header_only.truncate(BOOTLOADER_OFFSET + ESP_IMAGE_HEADER_LEN);
        assert!(matches!(
            validate_esp32_merged_factory_image(&header_only, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::SegmentHeaderMissing {
                component: ImageComponent::Bootloader,
                ..
            })
        ));

        let mut truncated_segment = synthetic_factory_image();
        truncated_segment[BOOTLOADER_OFFSET + ESP_IMAGE_HEADER_LEN + 4
            ..BOOTLOADER_OFFSET + ESP_IMAGE_HEADER_LEN + 8]
            .copy_from_slice(&0x7000_u32.to_le_bytes());
        assert!(matches!(
            validate_esp32_merged_factory_image(
                &truncated_segment,
                ChipFamily::Esp32,
                4 * 1024 * 1024
            ),
            Err(Esp32FactoryImageError::ImageExceedsComponentRange {
                component: ImageComponent::Bootloader
            })
        ));

        let mut bad_checksum = synthetic_factory_image();
        bad_checksum[BOOTLOADER_OFFSET + 47] ^= 1;
        assert!(matches!(
            validate_esp32_merged_factory_image(&bad_checksum, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::ImageChecksumMismatch {
                component: ImageComponent::Bootloader
            })
        ));

        let mut bad_digest = synthetic_factory_image();
        bad_digest[BOOTLOADER_OFFSET + 48] ^= 1;
        assert!(matches!(
            validate_esp32_merged_factory_image(&bad_digest, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::ImageDigestMismatch {
                component: ImageComponent::Bootloader
            })
        ));
    }

    #[test]
    fn rejects_chip_partition_md5_and_detected_flash_mismatches() {
        let image = synthetic_factory_image();
        assert!(matches!(
            validate_esp32_merged_factory_image(&image, ChipFamily::Esp32s3, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::ImageChipMismatch { .. })
        ));

        let mut wrong_mode = image.clone();
        wrong_mode[BOOTLOADER_OFFSET + 2] = 0;
        assert!(matches!(
            validate_esp32_merged_factory_image(&wrong_mode, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::ImageFlashSettingsMismatch {
                component: ImageComponent::Bootloader
            })
        ));

        let mut wrong_flash_size = image.clone();
        wrong_flash_size[BOOTLOADER_OFFSET + 3] = 0x10;
        assert!(matches!(
            validate_esp32_merged_factory_image(
                &wrong_flash_size,
                ChipFamily::Esp32,
                4 * 1024 * 1024
            ),
            Err(Esp32FactoryImageError::ImageFlashSettingsMismatch {
                component: ImageComponent::Bootloader
            })
        ));

        let mut bad_md5 = image.clone();
        bad_md5[PARTITION_TABLE_OFFSET + 5 * PARTITION_ENTRY_LEN + 16] ^= 1;
        assert!(matches!(
            validate_esp32_merged_factory_image(&bad_md5, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionMd5Mismatch)
        ));

        let mut no_md5 = image.clone();
        no_md5[PARTITION_TABLE_OFFSET + 5 * PARTITION_ENTRY_LEN
            ..PARTITION_TABLE_OFFSET + 6 * PARTITION_ENTRY_LEN]
            .fill(0xff);
        assert!(matches!(
            validate_esp32_merged_factory_image(&no_md5, ChipFamily::Esp32, 4 * 1024 * 1024),
            Err(Esp32FactoryImageError::PartitionMd5Missing)
        ));

        assert!(matches!(
            validate_esp32_merged_factory_image(&image, ChipFamily::Esp32, 512 * 1024),
            Err(Esp32FactoryImageError::PartitionOutsideDetectedFlash { .. })
        ));

        let mut unrelated_layout = image;
        unrelated_layout[PARTITION_TABLE_OFFSET + 12] = b'x';
        finalize_partition_table(&mut unrelated_layout, 5);
        assert!(matches!(
            validate_esp32_merged_factory_image(
                &unrelated_layout,
                ChipFamily::Esp32,
                4 * 1024 * 1024
            ),
            Err(Esp32FactoryImageError::PartitionLayoutMismatch)
        ));
    }
}
