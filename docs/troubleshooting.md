# Troubleshooting

## Captive portal does not appear

Confirm the serial log reports setup mode and an SSID beginning
`ChainWatcher-`. Join that network with its generated password, disable mobile
data or VPN interception temporarily if the operating system keeps routing
around the captive network, and open `http://192.168.4.1/` directly.

Do not expect a previously configured device to reopen setup merely because
Wi-Fi or an API is unavailable. It retains stale data and retries. Use the
profile's physical setup hook; the generic headless target exposes documented
developer serial hooks because no button pins are known.

## Endpoint probe fails

Use the structured failing stage:

| Stage | Check |
|---|---|
| Validation | Scheme, URL length, no embedded credentials, interval bounds, and supported source composition |
| DNS | Host spelling and local resolver/reachability |
| TCP | Host, port, firewall, service listener, and route |
| TLS | Certificate name, validity, trust chain, and device time |
| HTTP | Status, disabled redirects, rate limits, and compatible endpoint paths |
| Schema | Bounded response shape and numeric/string ranges |
| Capability | Required prototype endpoints are present |

Do not bypass certificate verification to diagnose TLS. Confirm the setup
browser clock is correct: the portal persists it as a forward-only floor and
rejects values older than the build. The firmware advances that floor only from
a verified HTTPS `Date` and uses no undeclared NTP. This alpha trusts only the
USERTrust RSA root, so another chain—or a provider chain rotation—fails closed.
After a long powered-off interval, reopen provisioning to refresh the floor if
a renewed certificate is not yet valid relative to stored time. Fix device
time, hostname, trust roots, or server configuration. Do not change HTTPS to
HTTP unless the service is genuinely self-hosted on a trusted LAN and the
explicit warning is accepted.

HTTP 429 and eligible 503 responses honor delta-seconds or IMF-fixdate
`Retry-After` values through a documented 24-hour scheduling horizon; larger
values are rejected instead of silently shortened. Date-form delays require an
authenticated response time. Other transient failures use bounded exponential
backoff with jitter. Authentication and schema errors are not retried
aggressively.

## Display says stale

Last-known-good blocks remain visible during outages. Candidate and confirmed
ages are independent, so one pane can recover before the other. Check the
connection/error category and last successful poll. A source failure does not
erase data or switch providers.

A block at the same height with another hash is a reorg replacement. The UI
corrects the confirmed pane and removes origin evidence tied to the displaced
hash.

## Serial device is missing or permission denied

List likely ports and current groups:

```bash
ls -l /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
id
```

Reconnect the cable, try a known data-capable cable, and check kernel logs.
Follow the distribution's `dialout`/`uucp` guidance or review the example udev
rule in `flasher/packaging/`. Do not run the complete GUI as root. Close serial
monitors and other programs that may own the port.

## Chip/profile mismatch

Stop. The headless profile expects an ESP32-family chip and 4 MiB flash; it
does not identify a display board. USB bridge metadata cannot prove the board
revision. Record hardware markings and follow
[Hardware profiles](hardware-profiles.md) before creating another profile.

## Firmware build problems

Use the pinned versions in [Building](building.md). Remove only generated
component output with `make clean`, then rerun the exact failing command.
Do not use destructive Git cleanup. When reporting a build issue, include
compiler/PlatformIO/Rust versions and the first relevant error, with paths and
identifying environment details redacted.

## Verified Release is unavailable

This is expected in the alpha: no production trusted public key or signed
release exists. Use mock mode to evaluate the GUI. Developer Image mode can
flash a local merged image only after deliberate enablement and compatibility
confirmation; it does not verify release authenticity.
