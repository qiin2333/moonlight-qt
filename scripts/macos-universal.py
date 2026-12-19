#!/usr/bin/env python3
"""Merge two deployed macOS applications or verify the architectures in a bundle."""

import argparse
import filecmp
import os
from pathlib import Path
import plistlib
import shutil
import stat
import subprocess
import sys
import tempfile


ARCHS = {"arm64", "x86_64"}
MACH_MAGIC = {
    bytes.fromhex(magic)
    for magic in ("feedface", "cefaedfe", "feedfacf", "cffaedfe",
                  "cafebabe", "bebafeca", "cafebabf", "bfbafeca")
}
# Build provenance can differ between the two runners. Bundle identifiers,
# versions, supported platforms and deployment targets must agree.
PLIST_BUILD_KEYS = {
    "BuildMachineOSBuild", "DTCompiler", "DTPlatformBuild", "DTPlatformVersion",
    "DTSDKBuild", "DTSDKName", "DTXcode", "DTXcodeBuild",
}


def is_macho(path):
    with path.open("rb") as src:
        return src.read(4) in MACH_MAGIC


def entries(bundle, skip_signatures=False):
    result = {}
    for path in bundle.rglob("*"):
        rel = path.relative_to(bundle)
        if skip_signatures and ("_CodeSignature" in rel.parts or
                (path.name == "CodeResources" and path.is_symlink() and
                 "_CodeSignature" in path.readlink().parts)):
            continue
        kind = stat.S_IFMT(path.lstat().st_mode)
        if kind == stat.S_IFLNK:
            if path.readlink().is_absolute() or not path.resolve(strict=True).is_relative_to(bundle):
                raise ValueError(f"{rel}: symlink leaves the bundle")
        elif kind not in (stat.S_IFDIR, stat.S_IFREG):
            raise ValueError(f"{rel}: unsupported file type")
        result[rel] = kind
    return result


def architectures(path):
    return subprocess.check_output(["lipo", "-archs", path], text=True).split()


def verify(bundle):
    info = plistlib.loads((bundle / "Contents/Info.plist").read_bytes())
    executable = bundle / "Contents/MacOS" / info["CFBundleExecutable"]
    if not executable.is_file() or not os.access(executable, os.X_OK) or not is_macho(executable):
        raise ValueError(f"{executable}: missing or invalid app executable")
    count = 0
    for rel, kind in entries(bundle).items():
        if kind == stat.S_IFREG and is_macho(bundle / rel):
            found = architectures(bundle / rel)
            if not ARCHS.issubset(found):
                raise ValueError(f"{rel}: expected both arm64 and x86_64, found {', '.join(found)}")
            count += 1
    print(f"Verified arm64 and x86_64 in {count} Mach-O files")


def merge_binary(arm, intel, dest, scratch):
    arm_archs = architectures(arm)
    if set(arm_archs) == ARCHS and filecmp.cmp(arm, intel, shallow=False):
        # Qt can deploy an identical universal framework into both bundles.
        shutil.copyfile(arm, dest)
    else:
        slices = []
        for path, arch, found in ((arm, "arm64", arm_archs),
                                  (intel, "x86_64", architectures(intel))):
            if arch not in found:
                raise ValueError(f"{path}: missing {arch} slice (found {', '.join(found)})")
            if len(found) > 1:
                thin = scratch / arch
                subprocess.run(["lipo", path, "-thin", arch, "-output", thin], check=True)
                path = thin
            slices.append(path)
        subprocess.run(["lipo", "-create", *slices, "-output", dest], check=True)
    # The packaging step signs nested code from the inside out, including
    # File Provider entitlements. An input signature belongs to its old bundle.
    subprocess.run(["codesign", "--remove-signature", dest], check=True)
    shutil.copymode(arm, dest)


def copy_resource(arm, intel, dest):
    if not filecmp.cmp(arm, intel, shallow=False):
        if arm.name != "Info.plist":
            raise ValueError(f"{arm}: resources differ between architectures")
        left = plistlib.loads(arm.read_bytes())
        right = plistlib.loads(intel.read_bytes())
        differences = {k for k in left.keys() | right.keys() if left.get(k) != right.get(k)}
        if differences - PLIST_BUILD_KEYS:
            raise ValueError(f"{arm}: mismatched Info.plist keys: {sorted(differences - PLIST_BUILD_KEYS)}")
    shutil.copy2(arm, dest)


def merge(arm, intel, output):
    if os.path.lexists(output) or any(output.is_relative_to(p) for p in (arm, intel)):
        raise ValueError(f"{output}: choose a new output path outside the inputs")
    left = entries(arm, skip_signatures=True)
    right = entries(intel, skip_signatures=True)
    if left != right:
        mismatches = sorted(p for p in left.keys() | right.keys() if left.get(p) != right.get(p))
        raise ValueError("Missing paths or file type mismatches: " + ", ".join(map(str, mismatches[:12])))

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        scratch = Path(temp)
        staged = scratch / output.name
        staged.mkdir()
        for rel in sorted(left):
            a, b, dest = arm / rel, intel / rel, staged / rel
            kind = left[rel]
            if kind == stat.S_IFDIR:
                dest.mkdir()
            elif kind == stat.S_IFLNK:
                if a.readlink() != b.readlink():
                    raise ValueError(f"{rel}: symlink targets differ")
                dest.symlink_to(a.readlink())
            else:
                if (a.stat().st_mode ^ b.stat().st_mode) & 0o111:
                    raise ValueError(f"{rel}: executable permissions differ")
                macho = is_macho(a)
                if macho != is_macho(b):
                    raise ValueError(f"{rel}: only one input is a Mach-O file")
                if macho:
                    merge_binary(a, b, dest, scratch)
                else:
                    copy_resource(a, b, dest)
        verify(staged)
        for rel in reversed(sorted(p for p, kind in left.items() if kind == stat.S_IFDIR)):
            shutil.copystat(arm / rel, staged / rel)
        shutil.copystat(arm, staged)
        staged.rename(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    build = commands.add_parser("merge", help="merge native app bundles before signing")
    for option in ("arm64", "x86_64", "output"):
        build.add_argument("--" + option, type=Path, required=True)
    commands.add_parser("verify", help="check every Mach-O file").add_argument("app", type=Path)
    args = parser.parse_args()
    if args.command == "verify":
        verify(args.app.resolve(strict=True))
    else:
        # Retain the final component to reject an existing (even dangling) symlink.
        output = args.output.parent.resolve() / args.output.name
        merge(args.arm64.resolve(strict=True), args.x86_64.resolve(strict=True), output)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, RuntimeError, plistlib.InvalidFileException,
            subprocess.CalledProcessError) as exc:
        sys.exit(f"macos-universal: {exc}")
