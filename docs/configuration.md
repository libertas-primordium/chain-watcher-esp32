# Configuration

Configuration schema version 1 is published at
[`schemas/configuration/v1.schema.json`](../schemas/configuration/v1.schema.json).
The persistent representation is versioned and integrity checked; it does not
need to be stored as JSON on the device.

## Provisioning flow

With no valid configuration, the firmware starts a temporary WPA2 setup network
named `ChainWatcher-XXXXXX`. Its random password is shown through the display
abstraction when available and printed to serial by the headless development
profile. Join it and open `http://192.168.4.1/`.

The portal is self-contained and uses no CDN. A proposal moves through:

```text
parse -> field validation -> DNS -> TCP -> TLS -> HTTP -> schema/capability
      -> staged generation -> atomic promotion
```

The probe result distinguishes validation, DNS, connection, TLS, HTTP, schema,
and capability failures. It marks a stage passed only when the transport
actually reached the following stage. A failed proposal leaves the active known-good
generation intact. Stored secrets are never returned. Submitting a blank secret
while editing means “leave it unchanged.”

The portal uses a random per-session CSRF token, same-origin checks, a strict
method/content-type allowlist, request throttling, and redacted errors. Its
project-owned nonblocking HTTP reader caps headers at 2 KiB, rejects chunked
requests and duplicate security headers, validates `Content-Length` before
reading a body, and stores at most 4 KiB. Partial secret-bearing bodies are
zeroed on every exit. It does not use wildcard CORS. Setup AP, DNS, and HTTP
services stop after successful promotion. The active-slot write is the commit
point: failure to remove the now-stale staged record afterward is logged, but
does not make the browser or running application behave as though promotion
failed.

## Prototype presets

| Preset | Status |
|---|---|
| Mempool API | Operational REST path |
| Bitcoin Node | Visible and documented; activation returns `unsupported_in_prototype` |
| Mining Pool | Visible and documented; activation returns `unsupported_in_prototype` |
| Advanced | Only mempool API work + mempool API chain + none/API attribution is accepted |

Advanced configuration represents `workSource`, `chainSource`, and
`eventSource` independently. The schema also names future RPC and Stratum
values so saved semantics remain explicit; prototype validation rejects
unimplemented combinations.

## Mempool-compatible API

Fields include:

- `baseUrl`: provider-neutral HTTP(S) origin without credentials;
- `network`: `mainnet`, `testnet`, `testnet4`, or `signet`;
- `transport`: `rest` in this prototype;
- `tipPollSeconds`: 15–3600, default 15;
- `projectionPollSeconds`: 60–3600, default 60;
- optional canonical lowercase `expectedPoolSlug` (`a-z`, digits, `.`, `_`,
  and `-`);
- `trustedLanHttpAcknowledged`, `publicServiceAcknowledged`, and the explicit
  `publicProvider` selection flag.

Public mempool.space must be deliberately selected and acknowledged. It is not
contacted by default and is never a fallback. A public provider can observe
client IP address and request timing.

HTTPS verification fails closed. At initial setup, the browser supplies a
non-secret `clockBootstrapUnixSeconds` value; it must be plausible and no older
than the firmware build timestamp. The promoted value is persisted as a
forward-only floor and is advanced only from an authenticated HTTPS `Date`
header. Verified responses advance the live floor immediately; the active NVS
record is checkpointed only after at least six hours of additional trusted time
to bound flash wear. A failed runtime checkpoint is logged and cannot reject
otherwise usable source data; the next attempt waits for another checkpoint
interval. Staged provisioning records persist a forward authenticated floor
immediately so promotion never depends on volatile time. There is no undeclared
NTP request. Authenticated server time is accepted only within seven days of an
independent browser/persisted reference plus monotonic session elapsed time;
accepted responses do not move that reference, so a malicious endpoint cannot
ratchet the saved floor on every poll. A farther-ahead value fails a setup
probe and is ignored with a redacted warning at runtime. After a genuinely long
offline interval, re-enter setup with a correct browser clock. Recover a known
bad future floor by performing an explicit factory reset and provisioning
again. The staged local provisioning flow is the only path allowed to reseed a
future-poisoned runtime clock backward; network input and normal retries remain
strictly forward-only.

This alpha carries one USERTrust RSA trust root, not a general system CA bundle.
A self-hosted or public HTTPS endpoint whose certificate chain does not
terminate at that root fails closed. HTTP is available only for an explicitly
acknowledged self-hosted trusted-LAN endpoint. After DNS, the firmware also
checks the exact IPv4 address passed to `connect()` and rejects it unless it is
loopback, RFC1918, or link-local. There is no automatic TLS downgrade, and
redirects are disabled. The stored floor does not account for
powered-off time; after a long offline period, use provisioning with a correct
browser clock if certificate renewal is rejected.

## Future RPC and Stratum fields

RPC configuration keeps endpoint, authentication, TLS mode, username, and
secret separate. Use a URL such as `https://node.lan:8332/`, never one with
embedded credentials. Plain HTTP is a warned trusted-LAN-only choice. Remote
RPC belongs behind a private network/VPN or correctly verified TLS reverse
proxy and a dedicated least-privilege identity.

Stratum configuration keeps endpoint, observer worker, password, and TLS policy
separate; for example `stratum+ssl://pool.example:3333`. A future live adapter
will use a dedicated observer identity and accept only same-origin reconnects
by default. Pool credentials are never reused as RPC credentials.

## Runtime behavior

A previously working device that later loses Wi-Fi or its source stays in
normal mode, retains last-known-good block data, marks freshness/error state,
and retries with bounded backoff. It does not reopen setup automatically and
does not switch sources. Physical setup/factory-reset hooks exist in the board
abstraction; the generic headless profile exposes developer serial hooks
because no button pins are known.

Factory reset purges project configuration namespaces. Development images do
not make stored credentials resistant to a physical attacker, so dedicated
least-privilege credentials remain mandatory.
