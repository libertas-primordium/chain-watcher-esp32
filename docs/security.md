# Security and privacy

Chain Watcher is a networked, credential-bearing embedded prototype plus a
firmware flasher. The design fails closed at trust boundaries and keeps
degraded states visible.

## Network sources

Public API use is opt-in. The selected provider can observe client IP address,
request timing, requested network paths, and the firmware's bounded user-agent
metadata. The device has no telemetry and does not contact a project-owned
service.

A failed local/private source is never silently replaced by a public source.
Redirects are disabled, and credentials are never forwarded to another origin.
The live HTTPS REST path verifies the certificate and hostname and disables
redirects. There is no automatic insecure mode or HTTPS-to-HTTP downgrade.
Self-hosted HTTP requires an explicit trusted-LAN acknowledgement, and the
resolved IPv4 address actually used for the connection must remain loopback,
RFC1918, or link-local. This prevents a local-looking hostname from authorizing
plain HTTP to a public address. Secure
WebSocket and remote Stratum TLS remain deferred interfaces, not live claims.

The alpha trust store contains only the USERTrust RSA root. A provider whose
chain does not terminate there fails closed; certificate-chain rotation can
therefore make an endpoint unavailable until a reviewed trust-store update.
Provisioning supplies a browser time floor no older than the build timestamp.
That floor persists and advances only from a verified HTTPS response's `Date`.
The live floor advances on every newer valid response, while active NVS is
checkpointed at coarse six-hour intervals to limit flash wear; provisioning
persists its staged floor immediately. A failed runtime checkpoint is reported
without discarding usable block data. The device contacts no undeclared NTP
server and does not call build metadata synchronized time. A persisted floor
cannot measure powered-off time, so it
cannot independently detect certificate expiry during a long offline interval.
This residual limitation must be resolved before stable release.

An authenticated endpoint cannot choose an arbitrary future clock. Each Wi-Fi
configuration session keeps an independent reference consisting of the
browser/persisted floor plus monotonic elapsed time; accepted `Date` values do
not move that reference. A response more than seven days ahead is rejected, so
repeated polls cannot ratchet their own ceiling. Provisioning fails visibly on
such a response; runtime keeps last-known-good data and logs the rejected clock
observation without persisting it. A device legitimately powered off for more
than seven days may require explicit setup recovery. If a saved floor is known
to be wrong, use the headless `factory-reset CONFIRM` command (or a future
verified hardware reset control), then provision again with a correct browser
clock. Only that explicit local provisioning path may reseed a future-poisoned
runtime clock backward; rollback is never accepted silently from a network
source or ordinary active-source retry.

## Bitcoin RPC

Never expose Bitcoin RPC directly to the public Internet. Prefer a trusted LAN
or private VPN; for remote use, place a carefully configured HTTPS boundary in
front of a dedicated least-privilege RPC identity. Restrict it to the read-only
methods the clock needs. Do not reuse pool/ckpool credentials, wallet
credentials, or an administrator cookie.

RPC credentials use dedicated fields, not URL userinfo. Authorization headers,
complete configuration objects, endpoint addresses, and returned server
messages are excluded from normal logs and support reports. Wallet methods are
out of scope.

## Provisioning

The temporary AP uses a random WPA2 password. Portal write requests require a
random per-session CSRF token, a captive-mode same-origin check, and an allowed
method and content type. A fixed-size HTTP reader rejects oversized declared
bodies before reading them, rejects transfer encoding and duplicate security
headers, and zeroes partial request bodies. Configuration tests are
rate-limited. Portal response writes also have aggregate and inactivity
deadlines, so a client that stops reading cannot indefinitely block the main
loop. There is no wildcard CORS.

Captive-network discovery GETs with a foreign `Host` receive only a fixed
redirect to `http://192.168.4.1/`; the supplied host is never reflected.
Setup API routes and all mutations retain strict local-host enforcement.

New settings are staged, validated, probed, and atomically promoted. The active
record write is the commit point; a later staged-record cleanup failure is
logged but cannot make the UI retain an obsolete in-memory generation. A
failure before that commit point leaves the last known-good generation in
place. Stored secrets are never returned to the browser; blank secret input
means unchanged. Structured errors carry the failing stage but remove secrets
and unbounded upstream text.

Development-mode NVS may be physically extractable. Use dedicated credentials
that can be revoked. Factory reset purges project namespaces, but it cannot
promise forensic erasure of all flash history.

## Parser and runtime safety

All external input is hostile. REST, JSON-RPC, Stratum lines, URLs, manifests,
and portal bodies have byte, nesting, count, numeric, line, string, response,
and inactivity limits appropriate to their boundary. Integer overflow and
partial input are errors. Failed parsing publishes no partial state, and
last-known-good display data remains visibly stale.

The device REST transport applies one 45-second request deadline before its
blocking DNS call and carries the remaining budget through TCP, TLS, writes,
headers, and body reads. The pinned Arduino DNS API has no timeout overload and
can block for about 31 seconds internally; a result returned after the total
deadline is rejected. Response headers and `Content-Length` are bounded and
validated. Chunked bodies are decoded under separate chunk/body/metadata/trailer
limits, while responses without an explicit length use bounded connection-close
framing. Ambiguous or unsupported framing fails closed, and redirects remain
disabled.

The retained first mempool object is decoded by a shared Arduino-free,
fixed-capacity cursor. Its successful path performs no dynamic allocation and
uses fixed arrays for the source fee range and normalized bands. The device
also preserves a 16 KiB heap reserve before entering the decoder so even a
malformed-input error path can be reported safely. Projection and confirmed
requests remain separately deadline-bounded; a generation token prevents a
cancelled or replaced two-request operation from starting its second request
or publishing a late result.

The device never buffers a complete mempool or production GBT. Detailed
projected transaction streams are disabled. A future GBT parser must stream
large transaction data strings without allocation and pass malformed corpus,
arbitrary chunk-boundary, sanitizer, fuzz, and device resource tests before
activation.

Network callbacks publish to bounded queues. Replaceable state may coalesce;
new-block, mining-event, and reorg transitions cannot disappear silently.
Older asynchronous responses cannot replace newer sequence state.

## Mining and attribution

The device does not mine, hash, generate shares, or submit shares. Passive
Stratum observation uses a dedicated identity. It does not evade a pool's
zero-share connection policy.

Source richness and block origin are separate. A new job or changed previous
hash is not pool authorship evidence. Mempool API pool attribution is a
third-party claim and receives weaker wording. Stronger celebration requires
stronger evidence tied to the confirmed active-chain block; reorgs remove or
revise badges.

## Flasher and release trust

Verified mode accepts only schema/project-compatible manifests with a valid
detached Ed25519 signature from an embedded trusted public key. Artifact URL,
offset, size, SHA-256, chip, flash, partition, and configuration compatibility
are checked before destructive work. Missing signatures and unsigned assets
fail closed.

No production private signing key belongs in source, fixtures, developer
machines, support reports, or CI artifacts. A future key lives only in a
protected release system. Unsigned files are restricted to a visually distinct,
deliberately enabled Developer Image mode and can never be called verified.

The GUI does not run as root by design or install udev files silently. Reports
are redacted by construction and never uploaded automatically.

## Reporting

Follow [the security policy](../SECURITY.md). Do not include secrets, private
keys, private endpoints, raw flash/NVS dumps, or unredacted support bundles in
public issues.
