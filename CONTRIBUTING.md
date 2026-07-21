# Contributing to Chain Watcher ESP32

Thank you for helping build a truthful, bounded Bitcoin block clock. The
project is Apache-2.0 licensed; contributions must have known provenance and be
compatible with that license.

## Before changing code

1. Read [Architecture](docs/architecture.md),
   [Source semantics](docs/source-semantics.md), and
   [Security](docs/security.md).
2. Build the affected component with the commands in
   [Building](docs/building.md).
3. Keep firmware, host model, renderer, protocol adapters, portal, and flasher
   trust logic behind their existing interfaces.
4. Use synthetic, bounded fixtures. Remove endpoints, worker identities,
   credentials, serial numbers, local paths, and other private details.

The display must not conflate a local RPC template, pool job, and public
projection. The device never mines and no code may create or submit shares.

## Tests and review

Every defect fix should add a regression test that fails before the fix and
passes after it. For externally controlled input, include valid, malformed,
truncated, oversized, stale, and boundary cases. Security, concurrency,
parsing, protocol, migration, and flashing changes need adversarial review in
addition to ordinary happy-path tests.

Run:

```bash
make format
make check
```

If a required tool or physical device is unavailable, name the exact command
not run and the remaining risk. Passing tests are evidence, not proof; inspect
the diff, all callers, error paths, resource bounds, and cross-component
contracts.

## Adding a hardware profile

Do not infer pins from a product photograph or reuse a similar board's pinout.
Provide:

- exact board and revision markings;
- ESP32 family, detected flash size, and PSRAM evidence;
- display controller, resolution, bus, pinout source, backlight behavior, and
  safe bus rate;
- button/touch and bootloader behavior;
- clear photos with serial numbers, Wi-Fi names, and private details removed;
- successful profile build, factory flash, portal flow, rendering evidence,
  minimum free heap, task stack high-water marks, and render duration.

See [Hardware profiles](docs/hardware-profiles.md).

## Adding a source adapter

Adapters publish typed events or complete normalized snapshots. They do not
render, mutate active portal state, or silently select another source.
External-input limits and timeout/retry behavior must be explicit. New protocol
methods and network contact must be documented and fixture-tested.

For Stratum, use a dedicated passive observer identity: never hash, generate
fake shares, or call `mining.submit`. For RPC, never request wallet methods or
forward credentials across an origin change.

## Pull requests

Keep changes scoped and include:

- what behavior changed and why;
- exact commands and results;
- user-visible or schema changes;
- resource measurements where applicable;
- hardware evidence when claimed;
- remaining risks and follow-up work.

Never include credentials, private keys, real private endpoints, unredacted
logs, signing material, firmware dumps, or support reports.

