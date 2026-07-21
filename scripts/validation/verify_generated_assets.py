#!/usr/bin/env python3
"""Verify deterministic portal embedding and, optionally, the committed SVG."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_embed(output: Path) -> None:
    subprocess.run(
        [
            sys.executable,
            str(ROOT / "scripts/build/embed_web.py"),
            "--source-dir",
            str(ROOT / "firmware/web/src"),
            "--output",
            str(output),
        ],
        cwd=ROOT,
        check=True,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--simulator", type=Path)
    parser.add_argument(
        "--svg",
        type=Path,
        default=ROOT / "docs/images/prototype-ui.svg",
    )
    args = parser.parse_args()

    with tempfile.TemporaryDirectory(prefix="chain-watcher-assets-") as temporary:
        temporary_path = Path(temporary)
        first_header = temporary_path / "portal-assets-a.hpp"
        second_header = temporary_path / "portal-assets-b.hpp"
        run_embed(first_header)
        run_embed(second_header)
        if first_header.read_bytes() != second_header.read_bytes():
            print("portal embedding is not deterministic", file=sys.stderr)
            return 1

        if not args.svg.is_file():
            print(f"missing committed prototype SVG: {args.svg}", file=sys.stderr)
            return 1
        svg_text = args.svg.read_text(encoding="utf-8")
        if "<svg" not in svg_text or "PROJECTED" not in svg_text:
            print("prototype SVG lacks expected structural/source labels", file=sys.stderr)
            return 1

        if args.simulator:
            generated_svg = temporary_path / "prototype-ui.svg"
            subprocess.run(
                [
                    str(args.simulator.resolve()),
                    "--fixture",
                    str(ROOT / "fixtures/mempool-api/combined_valid.json"),
                    "--kind",
                    "mempool",
                    "--layout",
                    "landscape",
                    "--width",
                    "320",
                    "--height",
                    "240",
                    "--output",
                    str(generated_svg),
                ],
                cwd=ROOT,
                check=True,
            )
            if generated_svg.read_bytes() != args.svg.read_bytes():
                print(
                    "committed prototype SVG differs from simulator output "
                    f"(expected {sha256(args.svg)}, generated {sha256(generated_svg)})",
                    file=sys.stderr,
                )
                return 1

    print(f"generated assets verified (SVG sha256 {sha256(args.svg)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

