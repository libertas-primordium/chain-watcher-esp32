# Release automation boundary

Stable release publication is intentionally not implemented in this alpha
prototype. A future protected release job must build every supported hardware
profile, derive sizes and hashes from those outputs, create the version-1
manifest, sign its canonical bytes with an Ed25519 key held outside this
repository, and publish only after hardware validation.

The scripts in `scripts/build/` can create development metadata. They never
create a trusted signature and their output must remain in the flasher's
explicit Developer Image mode. Do not repurpose an unsigned CI artifact as a
stable release.

Before adding a release workflow, document and test:

- protected signing-key custody and public-key rotation;
- exact canonical serialization and detached-signature format;
- factory-image and compatible-update partition rules;
- per-profile real-device evidence;
- rollback and partial-publication behavior; and
- review gates that prevent unsigned assets from being labeled stable.
