"""Dynamic Windows toolchain resolution for offline fixture runners.

Set LHOLO_CLANG_CL to select a validated LLVM binary. Visual Studio is found
with vswhere (or VCToolsInstallDir), and the newest installed MSVC/Windows SDK
is selected unless LHOLO_MSVC_VERSION/LHOLO_WINDOWS_SDK_VERSION overrides it.
"""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess


def _version_key(value: str):
    return tuple(int(part) if part.isdigit() else part for part in re.split(r"[.-]", value))


def _latest_directory(parent: Path, override: str | None, label: str) -> Path:
    if override:
        candidate = parent / override
        if not candidate.is_dir():
            raise RuntimeError(f"{label} {override!r} was not found under {parent}")
        return candidate
    candidates = [path for path in parent.iterdir() if path.is_dir()] if parent.is_dir() else []
    if not candidates:
        raise RuntimeError(f"No installed {label} found under {parent}")
    return sorted(candidates, key=lambda path: _version_key(path.name))[-1]


def _visual_studio_msvc() -> tuple[Path, str]:
    override = os.environ.get("LHOLO_MSVC_VERSION")
    direct = os.environ.get("VCToolsInstallDir")
    if direct:
        root = Path(direct.rstrip("\\/"))
        return root, override or root.name

    program_files_x86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    vswhere = Path(os.environ.get(
        "LHOLO_VSWHERE",
        str(Path(program_files_x86) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"),
    ))
    installations: list[Path] = []
    if vswhere.is_file():
        output = subprocess.check_output([
            str(vswhere), "-latest", "-products", "*",
            "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
            "-property", "installationPath",
        ], text=True)
        installations = [Path(line) for line in output.splitlines() if line.strip()]
    else:
        # Portable fallback for environments without the VS Installer component.
        root = Path(program_files_x86) / "Microsoft Visual Studio"
        installations = [path for path in root.glob("*/*") if path.is_dir()]

    for installation in installations:
        msvc_root = installation / "VC" / "Tools" / "MSVC"
        if msvc_root.is_dir():
            selected = _latest_directory(msvc_root, override, "MSVC version")
            return selected, selected.name
    raise RuntimeError("Visual Studio C++ tools were not found; install VC Tools or set VCToolsInstallDir")


def _windows_sdk() -> tuple[Path, str]:
    root = Path(os.environ.get("WindowsSdkDir", os.environ.get(
        "ProgramFiles(x86)", r"C:\Program Files (x86)") + r"\Windows Kits\10"))
    version = _latest_directory(root / "Include", os.environ.get("LHOLO_WINDOWS_SDK_VERSION"), "Windows SDK")
    return root, version.name


def resolve_toolchain() -> dict:
    configured = os.environ.get("LHOLO_CLANG_CL")
    llvm_root = os.environ.get("LHOLO_LLVM_ROOT")
    candidates = [configured] if configured else []
    if llvm_root:
        candidates.append(str(Path(llvm_root) / "bin" / "clang-cl.exe"))
    candidates.extend([shutil.which("clang-cl.exe"), shutil.which("clang-cl")])
    clang = next((Path(value).resolve() for value in candidates if value and Path(value).is_file()), None)
    if clang is None:
        raise RuntimeError("clang-cl was not found; set LHOLO_CLANG_CL or LHOLO_LLVM_ROOT, or add LLVM to PATH")

    msvc, msvc_version = _visual_studio_msvc()
    sdk, sdk_version = _windows_sdk()
    include = [msvc / "include"] + [sdk / "Include" / sdk_version / name for name in ("ucrt", "shared", "um", "winrt")]
    lib = [msvc / "lib" / "x64"] + [sdk / "Lib" / sdk_version / name / "x64" for name in ("ucrt", "um")]
    missing = [str(path) for path in include + lib if not path.exists()]
    if missing:
        raise RuntimeError("Toolchain include/lib paths are missing: " + ", ".join(missing))

    env = dict(os.environ)
    env["INCLUDE"] = ";".join(map(str, include))
    env["LIB"] = ";".join(map(str, lib))
    env["PATH"] = ";".join(filter(None, [str(clang.parent), str(msvc / "bin" / "HostX64" / "x64"), env.get("PATH", "")]))
    return {
        "clang_cl": clang,
        "msvc": msvc,
        "msvc_version": msvc_version,
        "windows_sdk": sdk,
        "windows_sdk_version": sdk_version,
        "env": env,
    }


def metadata(toolchain: dict) -> dict:
    clang: Path = toolchain["clang_cl"]
    return {
        "clang_cl": str(clang),
        "clang_cl_sha256": hashlib.sha256(clang.read_bytes()).hexdigest(),
        "msvc": str(toolchain["msvc"]),
        "msvc_version": toolchain["msvc_version"],
        "windows_sdk": str(toolchain["windows_sdk"]),
        "windows_sdk_version": toolchain["windows_sdk_version"],
    }


def environment(toolchain: dict, out: Path) -> dict:
    env = dict(toolchain["env"])
    env["TEMP"] = env["TMP"] = str(out)
    return env
