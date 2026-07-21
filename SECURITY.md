# Security policy

Chain Watcher ESP32 is an early alpha. There is currently no stable supported
release and no production signing key or trusted release channel.

## Reporting a vulnerability

Do not publish credentials, private infrastructure, exploit details, or device
dumps in a public issue. Use the repository host's private security-advisory
feature when it is available. This project does not currently publish a
separate security email address; do not guess or send reports to unrelated
addresses. If private reporting is unavailable, open a minimal public issue
asking the maintainers to establish a private channel without including
sensitive details.

Include the affected version or revision, component, impact, a minimal
reproduction, and whether physical access is required. Use synthetic values
and redact logs.

## Security boundaries

- The device is not a miner and stores no wallet secrets.
- Wi-Fi, RPC, API, and Stratum credentials may be physically extractable from
  development hardware. Use dedicated least-privilege credentials.
- Public API use is explicit opt-in and exposes client IP/request timing to the
  selected provider.
- Plain HTTP is allowed only as an acknowledged trusted-LAN mode. HTTPS and
  remote TLS fail closed; redirects and cross-origin credential forwarding are
  disabled.
- Stable flasher mode accepts only a correctly signed manifest and verified
  artifacts. Unsigned local files are limited to explicit Developer Image
  mode.

See [docs/security.md](docs/security.md) for the public threat boundaries and
hardening status.
