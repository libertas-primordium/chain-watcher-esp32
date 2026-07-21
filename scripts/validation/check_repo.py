#!/usr/bin/env python3
"""Run dependency-free repository, fixture, JSON, and safety checks."""

from __future__ import annotations

import json
from pathlib import Path
import re
import subprocess
import sys
from typing import Any


ROOT = Path(__file__).resolve().parents[2]
CONTROL_DOCUMENTS = (
    "AGENTS.md",
    "DESIGN_INTENT.md",
    "ROADMAP.md",
    "BUILD_HISTORY.md",
)
REQUIRED_FILES = (
    ".editorconfig",
    ".gitignore",
    "LICENSE",
    "README.md",
    "SECURITY.md",
    "VERSION",
    "schemas/configuration/v1.schema.json",
    "schemas/firmware-manifest/v1.schema.json",
    "fixtures/mempool-api/combined_valid.json",
    "fixtures/manifest/valid_v1.json",
    "docs/images/prototype-ui.svg",
    "firmware/platformio.ini",
    "flasher/Cargo.lock",
    "scripts/build/embed_web.py",
    "scripts/build/generate_build_info.py",
    "scripts/build/generate_dev_manifest.py",
    "scripts/build/merge_factory_image.py",
    "scripts/validation/verify_generated_assets.py",
)
SEMVER = re.compile(
    r"^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)"
    r"(?:-[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?"
    r"(?:\+[0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*)?$"
)
SHA256 = re.compile(r"^[0-9a-f]{64}$")


class ValidationFailure(RuntimeError):
    """A repository invariant was not satisfied."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValidationFailure(message)


def load_json(path: Path) -> Any:
    def reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
        result: dict[str, Any] = {}
        for key, value in pairs:
            if key in result:
                raise ValidationFailure(f"duplicate JSON key {key!r} in {path.relative_to(ROOT)}")
            result[key] = value
        return result

    with path.open("r", encoding="utf-8") as handle:
        return json.load(handle, object_pairs_hook=reject_duplicate_keys)


def check_json_syntax() -> int:
    count = 0
    for path in sorted(ROOT.rglob("*.json")):
        if any(
            part
            in {
                ".git",
                ".pio",
                ".platformio",
                ".venv",
                "node_modules",
                "target",
                "build",
            }
            for part in path.parts
        ):
            continue
        load_json(path)
        count += 1
    return count


def check_manifest_fixture() -> None:
    manifest = load_json(ROOT / "fixtures/manifest/valid_v1.json")
    require(manifest["schemaVersion"] == 1, "valid manifest schemaVersion must be 1")
    require(
        manifest["projectId"] == "chain-watcher",
        "valid manifest has the wrong projectId",
    )
    require(SEMVER.fullmatch(manifest["releaseVersion"]) is not None, "invalid SemVer")
    compatibility = manifest["configSchemaCompatibility"]
    require(
        1 <= compatibility["min"] <= compatibility["max"],
        "invalid configuration compatibility range",
    )
    profile_ids: set[str] = set()
    for profile in manifest["profiles"]:
        require(profile["id"] not in profile_ids, "duplicate profile ID")
        profile_ids.add(profile["id"])
        ranges: list[tuple[int, int]] = []
        for segment in profile["segments"]:
            require(SHA256.fullmatch(segment["sha256"]) is not None, "invalid SHA-256")
            start = segment["offset"]
            end = start + segment["size"]
            require(end > start, "empty or overflowed segment")
            require(
                all(end <= other_start or start >= other_end for other_start, other_end in ranges),
                "overlapping segments",
            )
            ranges.append((start, end))


def check_configuration_fixture() -> None:
    config = load_json(ROOT / "fixtures/configuration/valid_mempool_v1.json")
    require(config["schemaVersion"] == 1, "valid configuration schemaVersion must be 1")
    require(config["preset"] == "mempool_api", "prototype fixture must use mempool_api")
    advanced = config["advanced"]
    require(
        advanced["workSource"] == "mempool_api"
        and advanced["chainSource"] == "mempool_api"
        and advanced["eventSource"] in {"none", "mempool_pool_attribution"},
        "valid prototype fixture uses an unsupported source composition",
    )
    base_url = config["mempoolApi"]["baseUrl"]
    require("@" not in base_url, "credentials must not be embedded in a URL")
    require(
        15 <= config["mempoolApi"]["tipPollSeconds"] <= 3600,
        "tip poll interval is outside the supported range",
    )
    require(
        60 <= config["mempoolApi"]["projectionPollSeconds"] <= 3600,
        "projection poll interval is outside the supported range",
    )
    public_config = load_json(ROOT / "fixtures/configuration/valid_public_mempool_v1.json")
    public_api = public_config["mempoolApi"]
    require(
        public_api["baseUrl"] == "https://mempool.space/"
        and public_api["publicProvider"] is True
        and public_api["publicServiceAcknowledged"] is True,
        "public provider fixture must prove explicit selection and acknowledgement",
    )


def check_mempool_fixture() -> None:
    combined = load_json(ROOT / "fixtures/mempool-api/combined_valid.json")
    require(set(combined) == {"projected", "blocks"}, "combined fixture shape drifted")
    require(len(combined["projected"]) == 1, "combined fixture must retain one projection")
    require(len(combined["blocks"]) == 1, "combined fixture must retain one block")
    for key in ("id", "previousblockhash"):
        require(
            SHA256.fullmatch(combined["blocks"][0][key]) is not None,
            f"combined block {key} must be 32-byte lowercase hex",
        )


def check_control_documents() -> None:
    ignore = (ROOT / ".gitignore").read_text(encoding="utf-8")
    required_block = "\n".join(
        [
            "# Project-local control documents — never commit or publish",
            "/AGENTS.md",
            "/DESIGN_INTENT.md",
            "/ROADMAP.md",
            "/BUILD_HISTORY.md",
        ]
    )
    require(required_block in ignore, "the required .gitignore safety block is missing")

    tracked = subprocess.run(
        ["git", "ls-files", "--", *CONTROL_DOCUMENTS],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    require(not tracked, f"local control documents are tracked: {tracked}")

    for document in CONTROL_DOCUMENTS:
        result = subprocess.run(
            ["git", "check-ignore", "--quiet", "--", document],
            cwd=ROOT,
            check=False,
        )
        require(result.returncode == 0, f"{document} is not ignored")


def check_private_key_markers() -> None:
    marker_names = (
        "PRIVATE KEY",
        "RSA PRIVATE KEY",
        "EC PRIVATE KEY",
        "DSA PRIVATE KEY",
        "OPENSSH PRIVATE KEY",
    )
    markers = tuple("-----BEGIN " + name + "-----" for name in marker_names)
    candidates = subprocess.run(
        ["git", "ls-files", "-co", "--exclude-standard"],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.splitlines()
    for relative in candidates:
        if relative in CONTROL_DOCUMENTS:
            continue
        path = ROOT / relative
        if not path.is_file() or path.stat().st_size > 2_000_000:
            continue
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        require(
            not any(marker in text for marker in markers),
            f"private-key marker found in {relative}",
        )


def check_required_files_are_publishable() -> None:
    for relative in REQUIRED_FILES:
        ignored = subprocess.run(
            ["git", "check-ignore", "--quiet", "--", relative],
            cwd=ROOT,
            check=False,
        )
        require(
            ignored.returncode != 0,
            f"required public source is accidentally ignored: {relative}",
        )


def main() -> int:
    try:
        for relative in REQUIRED_FILES:
            require((ROOT / relative).is_file(), f"missing required file: {relative}")
        version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
        require(SEMVER.fullmatch(version) is not None, f"VERSION is not SemVer: {version}")
        json_count = check_json_syntax()
        for schema_path in (
            ROOT / "schemas/configuration/v1.schema.json",
            ROOT / "schemas/firmware-manifest/v1.schema.json",
        ):
            schema = load_json(schema_path)
            require(
                schema.get("$schema") == "https://json-schema.org/draft/2020-12/schema",
                f"{schema_path.relative_to(ROOT)} is not draft 2020-12",
            )
        check_manifest_fixture()
        check_configuration_fixture()
        check_mempool_fixture()
        check_control_documents()
        check_required_files_are_publishable()
        check_private_key_markers()
    except (OSError, ValueError, KeyError, ValidationFailure, subprocess.SubprocessError) as error:
        print(f"repository validation failed: {error}", file=sys.stderr)
        return 1

    print(f"repository validation passed ({json_count} JSON documents parsed)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
