# Vendored `wayland-scanner` security backport

This directory contains the source of the MIT-licensed
`wayland-scanner 0.31.10` crate published on crates.io. The original crate
archive has SHA-256:

```text
9c324a910fd86ebdc364a3e61ec1f11737d3b1d6c273c0239ee8ff4bc0d24b4a
```

The archive identifies upstream source commit
`a3d7927d87799b2955bf491b51c7c2a3a82da661`. Generated Cargo packaging
metadata and the crate-local lockfile are omitted. The backport changes the
`quick-xml` dependency constraint in `Cargo.toml` from `0.39` to `0.41` and
renames one `ByteRef::xml_content()` call to the 0.41-equivalent
`ByteRef::xml10_content()`. Those are the only functional differences. The
0.41 dependency bump is upstream security commit
`d07c4f91f28b42e5a485823ffd9d8d5a210b1053`; the required API rename is from
upstream commit `ec2d932855593d48aa83c76820f3efbcfea86d39`. Together they
address RUSTSEC-2026-0194 and RUSTSEC-2026-0195. Wayland protocol inputs
declare XML 1.0, so the explicit decoder preserves the released parser's
semantics.

To verify the source, download `wayland-scanner 0.31.10` from crates.io,
verify the archive digest above, extract it, and compare `src/`, `README.md`,
`CHANGELOG.md`, and `LICENSE.txt`. `README.md` has only a normalized final
newline; the other documentation/license files are byte-identical. Then
compare `Cargo.toml` semantics against the published `Cargo.toml.orig`,
accounting only for the documented `quick-xml` constraint and explanatory
comments. In `src/`, the only expected difference is the documented
`xml10_content` method rename.

Remove the workspace patch and this directory after a compatible crates.io
release of `wayland-scanner` depends on `quick-xml >= 0.41`. Re-run the full
locked build and `cargo-deny 0.20.2` policy check before accepting that change.
