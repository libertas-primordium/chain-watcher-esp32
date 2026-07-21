# Changelog

All notable public changes are recorded here. This project follows Semantic
Versioning for firmware and desktop application releases, with independent
versions for configuration schema, firmware-manifest schema, and partition
layout.

## [0.1.0-alpha.1] - 2026-07-20

### Added

- Initial clean-room Chain Watcher ESP32 repository scaffold.
- Host-testable normalized two-block model, state engine, renderer, and SVG
  simulator.
- Provider-neutral mempool-compatible REST prototype with bounded aggregate
  projection and latest-block parsing.
- Generic headless ESP32 development target and self-contained provisioning
  portal.
- Typed, explicitly deferred Bitcoin RPC/GBT and passive Stratum V1 boundaries.
- Linux Rust flasher prototype with strict manifest verification, mock backend,
  and explicit unsigned Developer Image mode.
- Version-1 public configuration and firmware-manifest schemas, synthetic
  fixtures, validation scripts, CI, and contributor documentation.

### Known limitations

- No physical display board or pinout has been selected or validated.
- Live Bitcoin RPC/GBT and Stratum networking are not enabled.
- No device flashing, signed stable release, or AppImage package is claimed.

