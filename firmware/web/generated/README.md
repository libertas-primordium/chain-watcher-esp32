# Generated portal assets

`scripts/build/embed_web.py` reads the three files in `../src/` in stable
filename order and writes `firmware/.generated/portal_assets.hpp`.

The generated header is intentionally ignored as build output. Do not edit or
commit it. The source assets are self-contained and make no network requests to
CDNs, analytics, telemetry, fonts, or other third-party resources.

