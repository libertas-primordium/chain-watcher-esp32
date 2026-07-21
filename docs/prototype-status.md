# Prototype status

Version `0.1.0-alpha.1` is an implementation prototype, not a stable device
release.

## Implemented

- Source-independent block hashes, integral monetary/unit types, capabilities,
  candidate/confirmed/origin summaries, fixed fee bands, and logical raster.
- Sequence-numbered complete-snapshot state publication, old-response
  rejection, independent freshness, last-known-good retention, tip/reorg
  transitions, event deduplication, and evidence upgrades.
- Provider-neutral mempool-compatible REST URL construction and one shared,
  fixed-capacity native/device decoder for the first projected block and newest
  confirmed block.
- Conservative polling and retry classification including `Retry-After`;
  TLS fail-closed and no redirects or silent fallback.
- Landscape/portrait two-block renderer, aggregate projection raster, confirmed
  fill, generic pool-work fixture, source-aware metric reflow, stale/error
  display, and a state-transition-driven nonblocking animation controller with
  reduced-motion behavior.
- Native deterministic SVG simulator and synthetic source-richness fixtures.
- Generic headless ESP32 lifecycle build and self-contained provisioning assets.
- Bounded nonblocking portal HTTP ingress and deadline-bounded response writes,
  exact probe-stage reporting, plus browser-provisioned forward-only TLS clock
  metadata.
- Versioned configuration validation and staged/active storage abstractions.
- Linux Rust flasher core, mock backend, device discovery/workflow GUI, explicit
  Developer Image mode, redacted support report, and strict signed-manifest
  verification core.
- Bounded ESP merged-image parsing with segment checksum/digest, chip/header,
  exact partition-layout/MD5, detected-flash, and pre-erase range enforcement;
  operation-scoped cancellation and close-safe joined worker lifetime.

## Scaffolded with explicit unsupported behavior

- Bitcoin RPC chain and `getblocktemplate` work sources.
- Streaming GBT parser contract that must later skip large transaction data
  without allocation.
- Stratum V1 work/event sessions, recent job fingerprints, and future
  same-origin reconnect policy.
- Isolated ckpool solved-message decoder and coinbase/job matching boundary.
- WebSocket transport for future selective block updates.
- LovyanGFX real-board profiles.
- Signed release acquisition and compatible-update preservation. Backend
  compatible-update requests are explicitly unsupported in this prototype.

Deferred calls return a typed unsupported result; controls do not report
success while doing nothing.

## Not claimed

- No real display controller, pins, board revision, or physical viewing test.
- No real-hardware Wi-Fi, captive portal, TLS, API polling, flash write, heap,
  watchdog, stack, or soak result without real hardware evidence.
  The headless firmware emits free/minimum heap plus main-loop and network-task
  stack high-water counters for the next hardware campaign; these are
  collection hooks, not claimed measurements.
- No general CA bundle or trusted-time source. The alpha has one USERTrust RSA
  root and a persisted clock floor that cannot measure powered-off time.
- No live Bitcoin RPC/GBT or Stratum networking.
- No authenticated proof of pool origin from the mempool API. Its pool tag is
  third-party attribution only.
- No production signing key, signed stable firmware, release acquisition,
  AppImage, compatible update, or release publication.

## Next evidence gates

Hardware work requires the identification checklist in
[Hardware profiles](hardware-profiles.md). If hardware evidence remains
unavailable, the next source pass is a bounded Bitcoin RPC chain adapter:
fake-server integration tests for capability probing, authentication and
method errors, tip/reorg ordering, missing `getblockstats`, TLS/redirect policy,
and proof that no wallet method is requested. Streaming GBT remains a separate
security-reviewed pass.
