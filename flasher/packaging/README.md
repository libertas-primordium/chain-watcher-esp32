# Linux packaging scaffold

This directory contains inputs for a future x86_64 AppImage:

- `AppRun` launches the bundled GUI without privilege escalation.
- `chain-watcher-flasher.desktop` provides desktop integration.
- `../assets/icon.svg` is the project-owned scalable icon.
- `99-chain-watcher.rules.example` is deliberately inert until a maintainer
  replaces its placeholders with USB identifiers verified from exact hardware.
- `build-appimage.sh` is an executable fail-closed CI/build placeholder. It
  refuses to create an artifact until the release prerequisites below exist.

An AppImage has not been produced or runtime-tested in this prototype. A release
packaging pass must:

1. build with the pinned Rust toolchain in a pinned, old-enough Linux container;
2. bundle all dynamically required GUI libraries;
3. install the binary, desktop entry, icon, notices, and license into AppDir;
4. run the AppImage on at least two clean Linux distributions;
5. verify mock mode and a real reference-board factory install;
6. publish it only with the signed release manifest and verified firmware
   artifacts.

Do not run the GUI as root. When device access fails, show the current
permission state and provide reviewed group/udev instructions. The application
must never install privileged files automatically.
