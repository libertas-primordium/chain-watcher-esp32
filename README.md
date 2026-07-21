# Chain Watcher ESP32

**Early functional prototype — `0.1.0-alpha.1`**

Chain Watcher is a small Bitcoin block clock for ESP32 devices. It shows one
next-work representation beside the latest confirmed block. It does **not**
mine, hash, generate shares, or send `mining.submit`.

![Chain Watcher two-block prototype](docs/images/prototype-ui.svg)

## The two-block idea

The left pane answers “what could come next?” and the right pane answers “what
was just confirmed?” The left object is always labeled by what its source can
actually establish:

- `LOCAL TEMPLATE` / `RPC TEMPLATE` means a template requested from a
  configured Bitcoin node.
- `POOL JOB` means work observed from a configured mining pool.
- `PROJECTED` / `PUBLIC PROJECTION` means an aggregate projection produced by
  a mempool-compatible API.

Those objects are not interchangeable. A public projection is not a miner's
exact template, and a changed Stratum job is not proof that a pool found a
block. Missing capabilities are omitted and the layout reflows instead of
inventing values.

## Connection profiles

| Profile | Candidate meaning | Prototype status |
|---|---|---|
| Bitcoin Node | Local RPC `getblocktemplate` | Configuration, interfaces, small fixtures, and explicit unsupported result are scaffolded; live RPC/GBT networking is deferred |
| Mining Pool | Passive Stratum V1 pool job | Message contracts, fixtures, attribution boundaries, and explicit unsupported result are scaffolded; live sessions are deferred |
| Mempool API | Provider-generated projected block | Live REST prototype for a configured public or self-hosted compatible API |
| Advanced | Independent work, chain, and event sources | Schema and portal UI are present; the prototype accepts only mempool API work + chain with no event source or API attribution |

Public mempool.space is offered only as an explicit user selection. It is never
an automatic fallback for a failed private source.

## Information richness

| Capability | Bitcoin RPC | Pool Stratum | Mempool API |
|---|---:|---:|---:|
| Exact candidate from that source | Rich local-policy template | Actual pool work | No; aggregate projection |
| Candidate transaction count | Yes | Pool-specific / often absent | Projected |
| Candidate fullness and fee bands | Richest after bounded GBT processing | Usually absent | Aggregate projected values |
| Confirmed block summary | Rich with chain calls | Requires a separate chain source | Rich compact summary |
| Immediate pool event | Adapter-dependent | Pool-dependent | No authenticated event |
| Pool attribution | Coinbase/local evidence | Job/event matching | Third-party API attribution only |

## What works in this alpha

- A provider-neutral mempool-compatible REST path retains only the first
  projected block and newest confirmed block, with bounded parsing, independent
  freshness, rate-limit classification, retry policy, and last-known-good
  retention.
- One normalized state model drives capability-aware landscape and portrait
  layouts, aggregate fee rasters, stale/error overlays, new-block transitions,
  and evidence-appropriate attribution treatment.
- The native simulator produces deterministic SVG from synthetic mempool, RPC,
  Stratum, stale, error, and celebration states.
- The generic `esp32dev_headless` development build exercises boot,
  provisioning, Wi-Fi, configured REST polling, normalized publication, and
  redacted serial summaries without claiming a display board.
- A self-contained mobile setup portal exposes three truthful presets. Only the
  mempool-compatible preset and its supported advanced composition can be
  activated in this prototype.
- The Linux Rust flasher provides a mock/demo backend, an explicit Developer
  Image path for a local merged binary, serial discovery, staged progress, and
  a strict signed-manifest core. Verified Release remains unavailable until a
  production public key and signed release exist.

Known boundaries are tracked in
[Prototype status](docs/prototype-status.md): no physical display profile has
been selected, no hardware flash is claimed, live RPC/GBT and Stratum sessions
are deferred, and no stable signed release or AppImage exists yet.

## Quick starts

### Host simulator

```bash
cmake -S firmware/host -B build/firmware-host
cmake --build build/firmware-host
./build/firmware-host/chain-watcher-sim --fixture fixtures/mempool-api/combined_valid.json --kind mempool --layout landscape --width 320 --height 240 --output /tmp/chain-watcher.svg
```

Use `--layout portrait --width 240 --height 320` for the stacked layout.

### PlatformIO development build

```bash
pio test -d firmware -e native
pio run -d firmware -e esp32dev_headless
```

The `esp32dev_headless` environment is a generic development compatibility
target, not a supported retail display. A merged image, when produced by the
pinned toolchain, is for deliberate local Developer Image flashing only.

### Linux flasher developer workflow

```bash
cd flasher
cargo +1.92.0 build --workspace --all-features --locked
cargo +1.92.0 run --locked --all-features -p chain-watcher-flasher -- --mock
```

In the GUI, deliberately enable **Developer Image**, select
`esp32dev-headless`, choose a local merged `.bin`, review its SHA-256 and
factory-install warning, then connect a matching ESP32 development board.
Mock mode exercises the workflow without USB writes. The initial desktop
flasher targets Linux.

### Captive setup portal

On a factory-fresh headless development build, read the generated setup SSID
and WPA2 password from serial, join `ChainWatcher-XXXXXX`, then open
`http://192.168.4.1/`. Choose the Mempool API preset, explicitly acknowledge
any public-provider contact or trusted-LAN HTTP warning, test the endpoint, and
save. Settings are staged and promoted only after validation; a failed edit
does not replace the known-good configuration.

## Build and test commands

```bash
make help
make bootstrap-check
make format
make lint
make test
make firmware-test
make firmware-build
make firmware-sim
make flasher-test
make flasher-build
make flasher-audit
make check
make clean
```

Direct Rust checks:

```bash
cd flasher
cargo +1.92.0 fmt --all -- --check
cargo +1.92.0 clippy --workspace --all-targets --all-features --locked -- -D warnings
cargo +1.92.0 test --workspace --all-features --locked
cargo +1.92.0 build --workspace --all-features --locked
cargo +1.92.0 deny --locked check
```

See [Building](docs/building.md) for prerequisites, exact dependency pins, and
generated-asset checks.

## Security and privacy

- Public API mode is opt-in. A provider can observe the client IP address and
  request timing.
- Do not expose Bitcoin RPC to the public Internet. Use a dedicated
  least-privilege identity on a trusted LAN or through a correctly verified
  TLS/VPN boundary.
- Credentials belong in dedicated fields, never URLs, logs, screenshots, or
  support reports. Portal read responses never return stored secrets; a blank
  secret on edit means unchanged.
- HTTPS verification fails closed. The firmware does not silently downgrade to
  HTTP, disable certificate checks, follow redirects, or switch to a public
  service. This alpha embeds one USERTrust RSA root rather than a general CA
  bundle; other certificate chains fail closed.
- Initial HTTPS setup requires a plausible browser-supplied time floor no older
  than the build timestamp. It advances only from a verified HTTPS `Date`; no
  undeclared NTP service is contacted. Powered-off time is not measured, which
  remains an explicitly documented alpha limitation.
- Verified flasher mode requires a valid Ed25519 detached signature plus size
  and SHA-256 checks. Unsigned local images are confined to visibly distinct
  Developer Image mode.
- The firmware and flasher collect no telemetry.

Read [Security](docs/security.md), [Configuration](docs/configuration.md), and
[Source semantics](docs/source-semantics.md) before connecting private
infrastructure.

## Contributing and license

Contributions are welcome; hardware support requires markings, a pinout source,
and real-device evidence without private information. Start with
[CONTRIBUTING.md](CONTRIBUTING.md) and
[Hardware profiles](docs/hardware-profiles.md). Security reports follow
[SECURITY.md](SECURITY.md).

New original code is licensed under the
[Apache License 2.0](LICENSE). Third-party dependencies retain their own
licenses; see [Building](docs/building.md) and [NOTICE](NOTICE).
