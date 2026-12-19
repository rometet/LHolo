#!/usr/bin/env python3
"""Validate the release ZIP and model its declared dir/preserve placements.

This is an offline package-contract check. It does not claim to run lip/tooth,
Minecraft, or a real mod-manager installation.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path, PurePosixPath
import sys
import tempfile
import zipfile

from check_release_metadata import read_version


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("zip", type=Path)
    parser.add_argument("--source", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root = args.source.resolve()
    errors: list[str] = []
    version = read_version(root)
    tooth = json.loads((root / "tooth.json").read_text(encoding="utf-8"))
    expected_zip = "LHolo-client-windows-x64.zip"
    if args.zip.name != expected_zip:
        errors.append(f"ZIP name {args.zip.name!r} != {expected_zip!r}")

    with zipfile.ZipFile(args.zip) as archive:
        names = archive.namelist()
        files = {name for name in names if not name.endswith("/")}
        for name in names:
            path = PurePosixPath(name)
            if "\\" in name or path.is_absolute() or ".." in path.parts:
                errors.append(f"unsafe ZIP path: {name}")
            if name.lower().endswith(".pdb"):
                errors.append(f"private PDB must not be published: {name}")

        required = {
            "LHolo/LHolo.dll",
            "LHolo/manifest.json",
            "LHolo/config.default.json",
            "LHolo/README.md",
            "LHolo/LICENSE",
            "LHolo/LICENSE.imgui.txt",
            "LHolo/THIRD_PARTY_NOTICES.md",
        }
        for name in sorted(required - files):
            errors.append(f"missing ZIP member: {name}")

        manifest_name = "LHolo/manifest.json"
        if manifest_name in files:
            manifest = json.loads(archive.read(manifest_name).decode("utf-8"))
            if manifest.get("version") != version:
                errors.append(f"ZIP manifest version {manifest.get('version')!r} != {version!r}")

        preserve = {
            item
            for variant in tooth.get("variants", [])
            for item in variant.get("preserve_files", [])
        }
        required_preserve = "mods/LHolo/config/config.json"
        if required_preserve not in preserve:
            errors.append(f"required preserve_files entry is missing: {required_preserve}")
        placements = [
            placement
            for variant in tooth.get("variants", [])
            for asset in variant.get("assets", [])
            if asset.get("type") == "zip"
            for placement in asset.get("placements", [])
        ]
        if not placements:
            errors.append("tooth.json has no ZIP placements")
        for placement in placements:
            if placement.get("type") != "dir":
                errors.append(f"unsupported placement type in offline check: {placement.get('type')}")
                continue
            prefix = placement["src"].replace("\\", "/").strip("/") + "/"
            if not any(name.startswith(prefix) for name in files):
                errors.append(f"placement has no ZIP members: {prefix}")

        def apply_placements(install_root: Path) -> None:
            for placement in placements:
                if placement.get("type") != "dir":
                    continue
                prefix = placement["src"].replace("\\", "/").strip("/") + "/"
                destination = install_root / placement["dest"].replace("\\", "/")
                for name in sorted(files):
                    if not name.startswith(prefix):
                        continue
                    relative = name[len(prefix):]
                    target = destination / relative
                    target_key = (Path(placement["dest"].replace("\\", "/")) / relative).as_posix()
                    if target.exists() and target_key in preserve:
                        continue
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(archive.read(name))

        with tempfile.TemporaryDirectory(prefix="lholo-empty-install-") as temporary:
            install_root = Path(temporary)
            apply_placements(install_root)
            installed_dll = install_root / "mods/LHolo/LHolo.dll"
            if not installed_dll.is_file():
                errors.append("empty-install model did not produce mods/LHolo/LHolo.dll")

        with tempfile.TemporaryDirectory(prefix="lholo-preserve-install-") as temporary:
            install_root = Path(temporary)
            original = b"existing-user-config\n"
            for name in preserve:
                path = install_root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(original)
            apply_placements(install_root)
            for name in preserve:
                if (install_root / name).read_bytes() != original:
                    errors.append(f"preserve_files model overwrote {name}")

    if errors:
        for error in errors:
            print(f"ERROR: {error}", file=sys.stderr)
        return 1
    print(f"release package PASS: {args.zip.name}; empty-install and preserve model PASS; lip NOT_RUN")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
