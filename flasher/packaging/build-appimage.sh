#!/bin/sh
set -eu

cat >&2 <<'EOF'
AppImage packaging is intentionally unavailable in prototype 0.1.
No pinned packaging container or real-hardware release profile has been
validated yet. Follow packaging/README.md; do not publish an unsigned local
bundle as a verified Chain Watcher release.
EOF
exit 2
