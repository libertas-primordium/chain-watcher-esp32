# Synthetic fixture corpus

Every fixture in this directory is invented for Chain Watcher tests. None was
downloaded from a live node, pool, API, device, or user environment.

- `mempool-api/` covers compact aggregate projections, latest confirmed blocks,
  optional extras, empty data, rate limiting, reorg/stale sequences, and
  bounded-input failures.
- `rpc/` contains small Core- and Knots-shaped JSON-RPC envelopes. The tiny GBT
  is a parser contract example, not a production DOM-parsing design.
- `stratum/` contains passive observer messages and isolated synthetic ckpool
  solved-message cases. No share or `mining.submit` fixture exists.
- `manifest/valid_v1.json` is structurally and semantically valid manifest
  metadata. Detached signature bytes are intentionally absent; it is not a
  trusted release. Cryptographic tests create deterministic ephemeral signing
  keys in memory. Files prefixed `invalid_` exercise schema or core-policy
  rejection.
- `configuration/` demonstrates self-hosted and explicitly opted-in public API
  configurations plus prohibited cases. Secret-looking fields contain only
  visible redaction placeholders.
- `malformed/` holds intentionally invalid/truncated input and must not be
  treated as ordinary JSON by bulk fixture loaders.

Keep payloads small and deterministic. New externally controlled parsers need
valid, truncated, malformed, boundary, oversized, and semantically invalid
coverage without real credentials, endpoints, worker names, or identifying
logs.
