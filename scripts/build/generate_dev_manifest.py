#!/usr/bin/env python3
"""Generate an unsigned development manifest from a local merged firmware image."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path


REPOSITORY_ROOT = Path(__file__).resolve().parents[2]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifact", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--profile-id", default="esp32dev-headless")
    parser.add_argument(
        "--display-name", default="Generic ESP32 Development Board (Headless)"
    )
    parser.add_argument("--chip-family", default="esp32")
    parser.add_argument("--minimum-flash-size", type=int, default=4 * 1024 * 1024)
    parser.add_argument("--partition-layout", default="prototype-4mb-v1")
    parser.add_argument(
        "--version",
        default=(REPOSITORY_ROOT / "VERSION").read_text(encoding="utf-8").strip(),
    )
    parser.add_argument("--revision", default="unknown")
    args = parser.parse_args()

    artifact = args.artifact.resolve()
    data = artifact.read_bytes()
    manifest = {
        "schemaVersion": 1,
        "projectId": "chain-watcher",
        "releaseVersion": args.version,
        "channel": "development",
        "buildRevision": args.revision,
        "partitionLayoutId": args.partition_layout,
        "configSchemaCompatibility": {"min": 1, "max": 1},
        "profiles": [
            {
                "id": args.profile_id,
                "displayName": args.display_name,
                "chipFamily": args.chip_family,
                "minimumFlashSize": args.minimum_flash_size,
                "segments": [
                    {
                        "artifact": artifact.name,
                        "offset": 0,
                        "size": len(data),
                        "sha256": hashlib.sha256(data).hexdigest(),
                    }
                ],
            }
        ],
        "signature": {
            "algorithm": "ed25519",
            "keyId": "development-unsigned",
            "encoding": "base64",
        },
    }

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        json.dumps(manifest, indent=2, ensure_ascii=True) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    print(
        "Generated development metadata only; no detached signature was created. "
        "Verified Release mode must reject this manifest."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
