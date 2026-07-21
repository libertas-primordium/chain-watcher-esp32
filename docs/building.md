# Building on Linux

The alpha is developed and packaged on Linux. The firmware uses PlatformIO,
the host simulator uses CMake and a C++17 compiler, and the flasher uses a
pinned Rust toolchain. End users of a future flasher package will not need
these developer tools.

## Prerequisites

On Debian- or Ubuntu-family development systems, the usual native prerequisites
are:

```bash
sudo apt install build-essential cmake git python3 python3-venv pkg-config libudev-dev libx11-dev libxcursor-dev libxi-dev libxrandr-dev libgl1-mesa-dev
```

Equivalent package names are fine on other Linux distributions. The GUI needs
an X11/OpenGL development stack; USB discovery needs `libudev`. Do not run
PlatformIO, Cargo, or the flasher GUI as root.

Create a repository-local ignored PlatformIO environment:

```bash
python3 -m venv .venv
.venv/bin/python -m pip install --upgrade pip
.venv/bin/python -m pip install platformio==6.1.19
```

Use `.venv/bin/pio` in place of `pio` if the environment is not activated.
Rust is pinned by `flasher/rust-toolchain.toml` to `1.92.0` with `rustfmt` and
`clippy`.

## Pinned firmware dependencies

`firmware/platformio.ini` is authoritative:

| Component | Pin | Primary license |
|---|---|---|
| PlatformIO Core | `6.1.19` | Apache-2.0 |
| PlatformIO native platform | `native@1.2.1` | Apache-2.0 |
| PlatformIO Espressif32 platform | `espressif32@7.0.1` | Apache-2.0 platform metadata; bundled tools retain their licenses |
| Arduino-ESP32 framework package | `3.20017.241212+sha.dcc1105b` | LGPL-2.1-or-later |
| ArduinoJson | `7.4.3` | MIT |
| LovyanGFX | `1.2.25` | MIT AND BSD-2-Clause (bundled attribution applies) |

The firmware is C++17. Project code uses strict warnings; the device target
disables exceptions and RTTI. Direct ESP-IDF/Arduino types remain behind
adapters.

## Firmware and native tests

```bash
pio test -d firmware -e native
pio run -d firmware -e esp32dev_headless
pio run -d firmware -e esp32dev_headless -t mergebin
```

`esp32dev_headless` is a development target, not validated display hardware.
The merged binary produced by `mergebin`, when supported by the pinned
toolchain, is intended for explicit Developer Image mode at offset zero.

After `mergebin`, exercise that exact output through the flasher's production
pre-erase validator with:

```bash
cd flasher
CHAIN_WATCHER_FACTORY_IMAGE=../firmware/.pio/build/esp32dev_headless/chain-watcher-esp32dev-headless.factory.bin cargo +1.92.0 test --locked -p chain-watcher-flasher-core --test platformio_factory_image validates_platformio_factory_image_with_production_parser -- --ignored --exact
```

This validates the ESP image segments, checksums and appended digests, chip and
flash header settings, partition-table MD5/termination, exact prototype layout,
and detected-flash bounds without connecting to or erasing a device.

Build the host simulator directly:

```bash
cmake -S firmware/host -B build/firmware-host
cmake --build build/firmware-host
ctest --test-dir build/firmware-host --output-on-failure
./build/firmware-host/chain-watcher-sim --kind mempool --layout landscape --output /tmp/chain-watcher.svg
```

The exact fixture-driven documentation command is:

```bash
./build/firmware-host/chain-watcher-sim --fixture fixtures/mempool-api/combined_valid.json --kind mempool --layout landscape --width 320 --height 240 --output docs/images/prototype-ui.svg
python3 scripts/validation/verify_generated_assets.py --simulator build/firmware-host/chain-watcher-sim
```

## Rust flasher

```bash
cd flasher
cargo +1.92.0 fmt --all -- --check
cargo +1.92.0 clippy --workspace --all-targets --all-features --locked -- -D warnings
cargo +1.92.0 test --workspace --all-features --locked
cargo +1.92.0 build --workspace --all-features --locked
cargo +1.92.0 run --locked --all-features -p chain-watcher-flasher -- --mock
```

Direct dependency versions are exact in `flasher/Cargo.toml`, and every
transitive version is fixed by committed `flasher/Cargo.lock`. Principal
licenses include:

| Direct dependency | Pin | License |
|---|---:|---|
| `base64` | `0.22.1` | MIT OR Apache-2.0 |
| `clap` | `4.5.37` | MIT OR Apache-2.0 |
| `ed25519-dalek` | `2.1.1` | BSD-3-Clause |
| `eframe` / `egui` | `0.35.0` | MIT OR Apache-2.0 |
| `espflash` | `4.5.0` | MIT OR Apache-2.0 |
| `hex` | `0.4.3` | MIT OR Apache-2.0 |
| `image` | `0.25.10` | MIT OR Apache-2.0 |
| `libc` | `0.2.186` | MIT OR Apache-2.0 |
| `md-5` | `0.10.6` | MIT OR Apache-2.0 |
| `reqwest` with rustls | `0.13.4` | MIT OR Apache-2.0 |
| `semver` | `1.0.26` | MIT OR Apache-2.0 |
| `serde` | `1.0.228` | MIT OR Apache-2.0 |
| `serde_json` | `1.0.140` | MIT OR Apache-2.0 |
| `serialport` | `4.8.1` | MPL-2.0 |
| `sha2` | `0.10.8` | MIT OR Apache-2.0 |
| `tempfile` (tests) | `3.19.1` | MIT OR Apache-2.0 |
| `thiserror` | `2.0.19` | MIT OR Apache-2.0 |

`deny.toml` defines the initial license/advisory/source policy. Install the
pinned policy tool with `cargo +1.92.0 install cargo-deny --locked --version
0.20.2`, then run from `flasher/`:

```bash
cargo +1.92.0 deny --locked check
```

The workspace temporarily vendors the exact MIT-licensed
`wayland-scanner 0.31.10` release source. Its only code/dependency changes are
the `quick-xml 0.41` constraint from upstream security commit
`d07c4f91f28b42e5a485823ffd9d8d5a210b1053` and its required
`xml10_content` API rename from
`ec2d932855593d48aa83c76820f3efbcfea86d39`. This closes
RUSTSEC-2026-0194 and RUSTSEC-2026-0195 without taking unrelated unreleased
Wayland API changes. Replace the local backport with the next compatible fixed
crates.io release; do not remove it while the released dependency selects a
vulnerable `quick-xml` version. Provenance and verification instructions are
in `flasher/vendor/wayland-scanner/VENDORING.md`.

Do not claim that audit passed unless that exact command completed. Review
upstream license files when updating a dependency; this table is not a
substitute for release-time notice generation.

## Schemas and generated assets

The Python build scripts use only the standard library:

```bash
python3 scripts/build/embed_web.py
SOURCE_DATE_EPOCH=1784505600 python3 scripts/build/generate_build_info.py
python3 scripts/validation/check_repo.py
python3 scripts/validation/verify_generated_assets.py
```

Portal and build-info headers are generated under `firmware/.generated/` and
ignored. They contain only static portal assets and redaction-safe version,
revision, dirty flag, timestamp, profile, partition, and schema metadata.
`SOURCE_DATE_EPOCH`, when supplied for a reproducible build, must be a plausible
release time (`1700000000` through `4102444800`). The provisioning portal uses
that timestamp only as a lower bound for browser-supplied TLS clock metadata;
the firmware does not claim the build timestamp is synchronized wall time.

For full JSON Schema validation, install a pinned validator in an isolated
environment and run:

```bash
.venv/bin/python -m pip install check-jsonschema==0.33.2
.venv/bin/check-jsonschema --schemafile schemas/configuration/v1.schema.json fixtures/configuration/valid_mempool_v1.json
.venv/bin/check-jsonschema --schemafile schemas/firmware-manifest/v1.schema.json fixtures/manifest/valid_v1.json
```

## Root targets

`make help` lists the supported entry points. `make check` runs non-hardware
repository validation, native C++ checks/builds, deterministic asset
verification, firmware compilation, Rust format/clippy/tests/build, and the
`cargo-deny 0.20.2` policy check described above. It does not flash a device.

`make clean` removes only known generated build output. It does not invoke Git,
erase firmware from hardware, or remove user configuration.
