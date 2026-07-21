# Architecture

Chain Watcher separates hardware, networking, source semantics, authoritative
state, and rendering so the same model can run on an ESP32 or in the host
simulator.

```text
board profile -> display adapter -> canvas
                                  ^
                                  |
source adapters -> coordinator -> immutable state -> renderer
      |                 ^
      v                 |
bounded transports   origin detectors
```

## Component boundaries

- `firmware/boards` describes compile-time hardware facts. The headless profile
  deliberately has no display pins. Display-specific LovyanGFX setup remains
  behind a project-owned adapter.
- `firmware/include/chainwatcher` contains source-independent types and narrow
  interfaces. Pure model, state, parser, validation, origin-policy, layout, and
  raster code must compile without Arduino or ESP32 headers.
- `firmware/src` contains platform integrations. Network callbacks publish
  bounded typed updates; they never render or directly mutate active
  configuration.
- `firmware/host` uses the production normalized model and renderer through an
  SVG canvas. Synthetic RPC, Stratum, and mempool states demonstrate different
  capability sets without pretending deferred network adapters are live.
- `firmware/web` is a self-contained captive portal embedded reproducibly into
  the firmware. It stages configuration and calls a probe boundary; it does not
  write the active slot directly.
- `flasher/crates/flasher-core` owns strict manifest, trust, compatibility, and
  support-report logic. `flasher-backend` isolates hardware operations behind
  `FlashBackend`; the GUI owns presentation and workflow state only.

## Normalized data flow

Work, chain, and mining-event responsibilities are independent even when a
preset points all of them at one provider:

```text
configured work source  ----\
configured chain source -----+-> coordinator -> BlockClockState(sequence N)
configured event source ----/          |
origin detectors ----------------------/
```

The coordinator validates complete input before publication and assigns a
monotonically increasing sequence. Older asynchronous responses cannot replace
newer state. Candidate and confirmed freshness are tracked independently. A tip
may update before its replacement candidate; the last known-good candidate
then remains visible and is marked stale.

Frequent replaceable candidate updates can coalesce in a bounded queue.
New-block, reorg, and mining-event transitions are non-coalescible and must
surface overflow rather than disappear silently. Timeout and freshness
decisions use an abstract monotonic clock.

## Rendering

The renderer consumes only `BlockClockState` plus canvas dimensions and
animation time. It performs no network or storage I/O and never changes
authoritative state. Capability flags select metrics deterministically:
missing data is omitted and neighboring regions reflow.

The primary layout always contains one candidate/work pane and one confirmed
pane. Landscape places them side by side; portrait stacks them. A mempool
projection uses an aggregate fee raster—no cell is presented as an individual
transaction. Synthetic RPC raster data is marked as fixture data internally,
and Stratum without fullness uses a generic pool-work graphic.

An observer converts immutable tip, attribution-upgrade, and reorg transitions
into requests for a nonblocking presentation state machine. Ordinary new
blocks, explicitly labeled third-party API attribution, stronger future pool
evidence, and reorg correction have distinct styles. Reduced-motion mode uses
a shortened presentation. Animations never upgrade origin evidence or mutate
the state snapshot.

## Security boundaries

All external input is untrusted. Transport and parser byte/count/depth/string
limits live at ingress, and failures publish no partial snapshots. The first
mempool response object is decoded by one Arduino-free fixed-capacity cursor
used by native and device paths; its accepted-input path performs no dynamic
allocation. Render text is bounded and sanitized. Framework strings, streams,
and global objects stop at adapters.

Configuration uses staged and active generations with an integrity check. A
successful validation/probe is required before atomic promotion. Secret values
use write-only paths, are excluded from diagnostics, and are not returned by
the portal.

Flasher trust is separate from GUI state and device I/O. Verified mode first
validates the signed manifest, compatibility, artifact size, and SHA-256.
Developer Image mode is a deliberate unsigned path and can never label its
input verified.
