#!/usr/bin/env python3
"""Check that the client version and release metadata describe one candidate."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys


def read_version(root: Path) -> str:
    match = re.search(
        r'lholo_client_version\s*=\s*"([^"]+)"',
        (root / "client_version.lua").read_text(encoding="utf-8"),
    )
    if not match:
        raise SystemExit("client_version.lua does not define lholo_client_version")
    return match.group(1)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--package-dir", type=Path)
    parser.add_argument("--tag", help="Expected tag, or refs/tags/<tag>")
    args = parser.parse_args()
    root = args.source.resolve()
    errors: list[str] = []
    version = read_version(root)
    if not re.fullmatch(r"[0-9A-Za-z][0-9A-Za-z.-]*", version):
        errors.append("client_version.lua must contain one non-empty version token")

    tooth = json.loads((root / "tooth.json").read_text(encoding="utf-8"))
    if tooth.get("version") != version:
        errors.append(f"tooth.json version {tooth.get('version')!r} != {version!r}")

    xmake = (root / "xmake.lua").read_text(encoding="utf-8")
    if "modVersion = lholo_client_version" not in xmake or 'includes("client_version.lua")' not in xmake:
        errors.append("the LHolo client target must use client_version.lua for modVersion")

    candidate = (root / "RELEASE_CANDIDATE.md").read_text(encoding="utf-8")
    if f"v{version}" not in candidate:
        errors.append(f"RELEASE_CANDIDATE.md does not identify v{version}")

    expected_zip = "LHolo-client-windows-x64.zip"
    for variant in tooth.get("variants", []):
        for asset in variant.get("assets", []):
            for url in asset.get("urls", []):
                rendered = url.replace("{{version}}", version).replace("{{tooth}}", tooth["tooth"])
                if f"/releases/download/v{version}/{expected_zip}" not in rendered:
                    errors.append(f"asset URL does not match v{version}/{expected_zip}: {url}")

    if args.tag:
        tag = args.tag.removeprefix("refs/tags/")
        if tag != f"v{version}":
            errors.append(f"tag {tag!r} != expected {('v' + version)!r}")

    if args.package_dir:
        package_dir = args.package_dir.resolve()
        manifest_path = package_dir / "manifest.json"
        if not manifest_path.is_file():
            errors.append(f"missing package manifest: {manifest_path}")
        else:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            if manifest.get("version") != version:
                errors.append(f"manifest version {manifest.get('version')!r} != {version!r}")
        for name in ("LHolo.dll", "README.md", "LICENSE", "THIRD_PARTY_NOTICES.md", "config.default.json"):
            if not (package_dir / name).is_file():
                errors.append(f"missing package file: {name}")

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print(f"release metadata PASS: v{version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
