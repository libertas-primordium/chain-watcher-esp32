# Linux flasher

The initial Chain Watcher flasher is a native Rust GUI for Linux. It is
architected so end users of a packaged release do not need Python, PlatformIO,
Cargo, or terminal commands.

## Current alpha workflow

Build and open the deterministic mock workflow:

```bash
cd flasher
cargo +1.92.0 run --locked --all-features -p chain-watcher-flasher -- --mock
```

The GUI shows serial devices, available USB metadata, and whether the current
user appears to have permission to open each device. USB VID/PID is only a hint;
the detected ROM chip and deliberately chosen profile are checked separately.

The only alpha profile is `esp32dev-headless`, a generic development target
with no display. It requires an ESP32-family chip and at least 4 MiB flash. It
does not imply support for any retail display product.

## Developer Image mode

Unsigned local firmware is allowed only through **Developer Image**, which is
off by default. The user must:

1. enable the visibly marked developer mode;
2. select the generic headless profile;
3. choose a local merged `.bin`;
4. review its calculated SHA-256 and the factory-install warning;
5. detect a compatible chip;
6. confirm before erase/write.

The progress model separates detect, validate, erase policy, write, verify, and
reset. A local file is never labeled verified, and enabling Developer Image
does not weaken Verified Release mode. Mock mode performs no USB or flash
write.

Before erase, validation bounded-parses both ESP images and all segment lengths,
checks their XOR checksums and appended SHA-256 digests, binds their chip and
flash headers to the selected ESP32 DIO/4 MiB/40 MHz profile, verifies the
partition-table MD5 and terminator, and requires the exact
`prototype-4mb-v1` partition entries. Every partition and the espflash-padded
write range must fit the detected flash. A header-only, truncated, unrelated,
or checksum-correct but wrong-layout image fails before erase/write.

While a worker operation is active, device, mode, image, drag-and-drop, and
erase-confirmation controls are locked. Cancellation is operation-scoped and
accepted only before destructive work. Once erase begins, a window-close
request is held until write, verification, reset, and session cleanup complete;
the worker is joined rather than detached at process exit.

Factory install may erase existing firmware and project configuration. Do not
use it on unidentified hardware. The manifest core checks exact
partition/configuration compatibility, but a configuration-preserving update
workflow is not offered or hardware-tested in this alpha. The backend rejects
every `CompatibleUpdate` request as explicit prototype-unsupported before any
erase/write.

## Verified Release trust model

Manifest schema version 1 is strict and rejects unknown fields, the wrong
project/schema, invalid semantic versions, duplicate profiles, overlapping
segments, unsafe ranges, non-HTTPS download URLs, and malformed hashes.

For verified mode, the flasher must:

1. parse and validate the typed manifest;
2. verify a detached Ed25519 signature over its documented compact canonical
   representation with an embedded trusted public key;
3. confirm chip, minimum flash, partition layout, and configuration
   compatibility;
4. verify each artifact's exact size and SHA-256 before any destructive step;
5. write and verify, then reset.

Detached Ed25519 signatures must use the exact canonical 88-character padded
Base64 representation of 64 bytes; malformed length/encoding is rejected before
key lookup. Missing or invalid signatures fail closed. No production public
key, signed release, or release acquisition service exists in this alpha, so
the Verified Release tab is visibly unavailable.

The signed bytes are the UTF-8 compact JSON reserialization of the already
validated typed manifest, with no insignificant whitespace and with fields in
the schema/struct declaration order: top-level metadata, compatibility
`min`/`max`, profile fields, segment fields, then signature metadata. The
detached signature bytes themselves are not embedded in that JSON. Unknown
fields are rejected before reserialization, so they cannot sit outside the
signature. This order-preserving representation is project-specific; producers
must use the shared manifest implementation instead of a generic
key-sorting/canonical-JSON guess.

## Serial permissions

Do not run the whole GUI with `sudo`. If a port is present but inaccessible,
inspect its group:

```bash
ls -l /dev/ttyUSB0
id
```

Distribution groups are commonly `dialout` or `uucp`. The packaging directory
contains a reviewable example udev rule, but the application does not install
privileged files automatically. Follow distribution guidance, review any rule,
install it only with deliberate administrator approval, then replug the device
and start a new login session if group membership changed.

## Support reports and privacy

Reports include application version, backend kind, selected profile, redacted
device metadata, stage, and error category. They exclude firmware contents,
local image paths, serial numbers where unnecessary, credentials, endpoints,
and environment secrets. Nothing is uploaded automatically; the flasher has no
telemetry.

## Packaging status

Desktop entry, icon, AppRun, and example udev assets are scaffolds. No AppImage
or Debian package is claimed until it is built and tested on clean Linux
systems. See `flasher/packaging/README.md`.
