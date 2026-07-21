# Chain Watcher firmware

This directory contains the C++17 firmware and native test/simulator targets for
Chain Watcher ESP32.

The only device environment in the prototype is `esp32dev_headless`. It targets
a generic 4 MiB ESP32 development module for development and architecture
validation. It is not a claim that an unidentified display product is supported.
No display, backlight, touch, or button pins are assigned.

## Pinned dependencies

| Component | Version | License |
|---|---:|---|
| PlatformIO Espressif 32 platform | 7.0.1 | Apache-2.0 |
| Arduino-ESP32 framework package | 2.0.17 (`3.20017.241212+sha.dcc1105b`) | LGPL-2.1-or-later |
| ArduinoJson | 7.4.3 | MIT |
| LovyanGFX | 1.2.25 | MIT/BSD and bundled component licenses |

The LovyanGFX dependency is compiled only as an adapter scaffold. A real adapter
cannot be enabled until the controller, bus, electrical pins, safe bus clock,
dimensions, rotation, and backlight polarity are established from hardware
evidence.

## Commands

```bash
pio test -d firmware -e native
pio run -d firmware -e esp32dev_headless
pio run -d firmware -e esp32dev_headless -t mergebin
```

When supported by the selected PlatformIO platform, `mergebin` writes a merged
factory image that the developer-mode flasher can program at offset zero.

The build scripts generate `firmware/.generated/build_info.hpp` and
`firmware/.generated/portal_assets.hpp`. The generated directory is build output;
edit the sources under `firmware/web/src/` instead.

## Headless lifecycle

On a device without a valid active configuration the firmware creates a WPA2
setup network named `ChainWatcher-XXXXXX`, prints the randomly generated setup
password to serial, and serves the captive portal at `http://192.168.4.1/`.
Configuration proposals are written to a staged NVS record, validated and
probed, and promoted only after a successful probe. A failed proposal does not
replace the last-known-good active record.

With an active Mempool API configuration, a worker task connects Wi-Fi and polls
only the compact projected-block and recent-block endpoints. HTTPS uses normal
certificate and host verification. Redirects are disabled. Trusted-LAN HTTP is
accepted only with an explicit persisted acknowledgement and only when the
resolved IPv4 address passed to the socket remains local/private. RPC and Stratum
presets return `unsupported_in_prototype`; they never silently select a public
API.

Each device HTTP poll uses one 45-second monotonic budget beginning before DNS.
Arduino-ESP32 2.0.17's blocking `hostByName()` has no caller timeout and can
consume up to its approximately 31-second internal ceiling; the firmware checks
the same deadline immediately afterward and discards late DNS results. TCP, TLS,
request write, response-head, and body-read limits use only the time remaining.
The project-owned response reader bounds aggregate headers, line length, header
count, decoded body size, chunk metadata, and trailers. It accepts validated
`Content-Length`, bounded `chunked`, or connection-close framing, never passes
chunk metadata to JSON parsing, and never follows redirects.

Confirmed and projection objects pass through the same Arduino-free,
fixed-capacity decoder used by host tests. Its accepted-input path performs no
dynamic allocation; the device preserves a 16 KiB free-heap reserve before
decoding. A generation token suppresses late results and prevents the second
request in a two-request probe from starting after cancellation. The overall
probe window allows both individually bounded requests plus Wi-Fi/time setup.

Before the first HTTPS probe, the setup browser supplies a non-secret Unix-time
floor. The portal rejects a floor older than the compiled build timestamp or
outside the bounded plausible range. A promoted floor is persisted in NVS,
seeds the clock after reboot, and advances only from an HTTP `Date` received
over an already certificate- and hostname-verified HTTPS connection. The
runtime floor advances for every newer valid response within seven days of an
independent provisioned/persisted reference plus monotonic elapsed time;
responses cannot ratchet that reference. Active NVS is checkpointed only after
a six-hour advance to bound flash wear, while a staged provisioning probe
persists its authenticated floor immediately. A failed runtime checkpoint is
logged without blocking otherwise valid polling. The firmware does not contact
an undeclared NTP service and never treats the build timestamp itself as
synchronized time.

This alpha embeds only the USERTrust RSA root. Any configured HTTPS chain that
does not terminate at that root—including after a provider certificate-chain
rotation—fails closed. Trusted-LAN HTTP remains available only with explicit
acknowledgement. The persisted floor cannot measure time spent powered off, so
after long offline periods it cannot independently prove current wall time or
detect that a previously accepted certificate expired during that downtime.
Reopen provisioning with a correct browser clock if a renewed certificate is
not yet valid relative to the stored floor. A release-capable pass needs an
authenticated time strategy and reviewed provider-neutral trust store.

The headless serial output is redacted and labels the candidate `PROJECTED` or
`PUBLIC PROJECTION`. It contains no Wi-Fi password, token, Authorization header,
or complete endpoint.
