use std::{env, path::PathBuf};

use chain_watcher_flasher_core::{
    validate_esp32_merged_factory_image_for_layout, ChipFamily, LoadedArtifact,
    MAX_FIRMWARE_ARTIFACT_BYTES,
};

/// Cross-component smoke test for a real PlatformIO `mergebin` output.
///
/// The ordinary Rust suite remains independent of generated firmware. Run this
/// test explicitly after the headless `mergebin` target and provide the output
/// through `CHAIN_WATCHER_FACTORY_IMAGE`.
#[test]
#[ignore = "requires an explicitly supplied PlatformIO merged factory image"]
fn validates_platformio_factory_image_with_production_parser() {
    let configured_path = PathBuf::from(
        env::var_os("CHAIN_WATCHER_FACTORY_IMAGE")
            .expect("CHAIN_WATCHER_FACTORY_IMAGE must name a generated merged image"),
    );
    let path = if configured_path.is_absolute() {
        configured_path
    } else {
        PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../..")
            .join(configured_path)
    };
    let artifact = LoadedArtifact::load(&path, MAX_FIRMWARE_ARTIFACT_BYTES)
        .expect("the generated image must load within the production size bound");
    let layout = validate_esp32_merged_factory_image_for_layout(
        artifact.bytes(),
        ChipFamily::Esp32,
        4 * 1024 * 1024,
        "prototype-4mb-v1",
    )
    .expect("the generated image must satisfy every production pre-erase check");

    assert_eq!(layout.app_offset, 0x10000);
    assert_eq!(layout.partition_count, 5);
}
