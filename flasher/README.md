# Chain Watcher Flasher

The Chain Watcher Flasher is the Linux desktop installation and recovery
application for Chain Watcher ESP32. This alpha builds a native `eframe`/`egui`
GUI, enumerates serial devices, integrates the `espflash` Rust library, and
implements the complete local Developer Image workflow behind a project-owned
backend interface.

The application has no telemetry and refuses to start as root. If a serial
device is inaccessible, review the packaged group/udev guidance instead of
running the complete GUI with `sudo`.

## Prototype modes

| Mode | Alpha behavior |
|---|---|
| Verified Release | Visible but unavailable. It remains fail-closed because no production release, detached signature, or trusted production public key exists yet. |
| Developer Image | Disabled by default. After two-step confirmation, accepts a deliberately selected local merged `.bin`, requires factory-erase confirmation, fully bounds and checks the ESP image segments/checksum/digest, ESP32 chip and DIO/4 MiB/40 MHz headers, partition-table MD5, and exact `prototype-4mb-v1` entries before erase. It then writes at offset zero, verifies the device checksum, and resets. Plain app binaries and unrelated layouts are rejected. |
| Mock/demo backend | `--mock` exposes a deterministic synthetic serial device and performs no hardware I/O. |

`esp32dev-headless` is a generic development profile, not a supported retail
board. USB bridge identifiers do not establish display-board identity.

## Build and test

The exact stable compiler is Rust 1.92.0:

```bash
cd flasher
cargo +1.92.0 test --workspace --all-features --locked
cargo +1.92.0 build --workspace --all-features --locked
cargo +1.92.0 fmt --all -- --check
cargo +1.92.0 clippy --workspace --all-targets --all-features --locked -- -D warnings
```

Run the GUI with a real backend:

```bash
cd flasher
cargo +1.92.0 run --locked --all-features -p chain-watcher-flasher
```

Run without hardware:

```bash
cd flasher
cargo +1.92.0 run --locked --all-features -p chain-watcher-flasher -- --mock
```

The image field supports a local path and drag-and-drop. The alpha intentionally
does not fetch a remote release. The future acquisition client already enforces
HTTPS with rustls verification, disables redirects, rejects URL credentials,
and bounds response size.

The selected image is loaded once into a 32 MiB-bounded immutable buffer.
Size, SHA-256, merged-image structure, and the flash write all use those exact
bytes, so replacing the selected path cannot change the artifact after
validation. Detection, flashing, verification, and reset execute on a dedicated
worker thread; progress is streamed back to the GUI. Workflow inputs are locked
while it is active, a second flash request is rejected, and cancellation belongs
to one immutable operation. Cancellation is honored at the final
pre-erase/write boundary because `espflash` 4.5 cannot safely interrupt an
in-progress erase or write. A close request during destructive work is deferred
until verification/reset and worker cleanup finish; the worker thread is joined
on process exit.

## Trust boundary

Manifest schema version 1 uses strict camelCase typed objects and rejects
unknown fields. Signatures are detached Ed25519 signatures over the compact
UTF-8 JSON produced by serializing the validated typed manifest in declared
field order. Stable mode requires:

1. a supported schema and project identifier;
2. a key ID present in the compiled trusted-key set;
3. a valid detached signature;
4. compatible chip, flash size, partition layout, and configuration schema;
5. exact artifact size and SHA-256 before erase/write.

No production private or public signing material is included in this alpha.
Unit tests generate deterministic synthetic keys in memory.

Support reports are constructed from bounded classifications. Raw backend error
strings, artifact paths, serial-device paths, and URLs are never inputs to the
report model.

## Dependency baseline

`Cargo.lock` is committed for the application workspace. Important direct
dependencies are pinned exactly:

| Dependency | Version | License |
|---|---:|---|
| Rust toolchain | 1.92.0 | Apache-2.0 / MIT |
| `eframe` / `egui` | 0.35.0 | Apache-2.0 / MIT |
| `espflash` | 4.5.0 | Apache-2.0 / MIT |
| `reqwest` (rustls) | 0.13.4 | Apache-2.0 / MIT |
| `serialport` | 4.8.1 | MPL-2.0 |
| `ed25519-dalek` | 2.1.1 | BSD-3-Clause |
| `serde` / `serde_json` | 1.0.228 / 1.0.140 | Apache-2.0 / MIT |
| `sha2`, `md-5`, `base64`, `hex` | 0.10.8 / 0.10.6 / 0.22.1 / 0.4.3 | Apache-2.0 / MIT |
| `clap` | 4.5.37 | Apache-2.0 / MIT |
| `thiserror` | 2.0.19 | Apache-2.0 / MIT |

The repository deny policy is the authority for allowed licenses. With
`cargo-deny 0.20.2` installed, run
`cargo +1.92.0 deny --locked check` from `flasher/`; do not
interpret the presence of configuration as evidence that an audit ran.

The Linux clipboard dependency temporarily uses a local copy of the exact
MIT-licensed `wayland-scanner 0.31.10` release source. Only the `quick-xml`
constraint from upstream security commit
`d07c4f91f28b42e5a485823ffd9d8d5a210b1053` and its required
`xml10_content` API rename from `ec2d932855593d48aa83c76820f3efbcfea86d39`
are changed, to close RUSTSEC-2026-0194 and RUSTSEC-2026-0195. See
`vendor/wayland-scanner/VENDORING.md`; replace the backport with the next
compatible fixed crates.io release.

## Known alpha limits

- No production trusted key or signed release acquisition is configured.
- Manifest compatibility policy is implemented, but every backend rejects
  `CompatibleUpdate` as explicitly unsupported in this prototype. Unsigned
  developer images are factory-only.
- `espflash` 4.5 cannot safely cancel through its callback once an erase/write
  has begun. Cancellation is honored before destructive work.
- USB flashing and reset have not been validated on real hardware by the source
  tree alone.
- AppImage packaging and multi-distribution runtime tests remain future work.
