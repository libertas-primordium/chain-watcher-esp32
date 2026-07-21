# Parser fuzzing next step

The manifest parser is strict, bounded to 256 KiB, and has malformed unit
tests. Continuous fuzzing remains a follow-up because `cargo-fuzz` is not a
runtime dependency of the end-user application.

The first harness should feed arbitrary bytes to
`chain_watcher_flasher_core::ValidatedManifest::parse`, then, for successful
parses, call `canonical_bytes` and reparse the result. Properties:

- no panic or unbounded input allocation;
- unknown and duplicate critical fields do not become valid;
- canonical output reparses to the same typed value;
- signature verification never succeeds without a trusted key and valid
detached signature.

The second harness should feed a bounded byte slice to
`validate_esp32_merged_factory_image`. Properties:

- no panic for truncated headers, partial partition entries, or extreme
  offsets/sizes;
- success requires valid ESP image headers at `0x1000` and the app offset
  declared by a valid partition entry at `0x8000`;
- overlapping, unterminated, misaligned, or overflowing partition layouts
  never validate;
- a plain application image beginning with `0xe9` at offset zero never
  validates as an offset-zero merged factory image.
