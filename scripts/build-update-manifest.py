#!/usr/bin/env python3
"""Build, check and verify the signed Moonlight V+ update manifest.

The manifest tells installed clients which release is current and which
package to download on each platform. It is uploaded as the last asset of a
stable release, so any manifest a client can see only describes packages that
are already on the release.

Subcommands:
  check-uploaded  Every expected package is on the release, fully uploaded and
                  byte-identical to the local build artifact.
  build           Write SHA256SUMS.txt and the signed moonlight-vplus-update.json.
  verify          Check a manifest against the public certificate and a release tag.

Signing follows AlkaidLab/sunshine-client-fingerprint-rules: the exact payload
bytes are signed with RSA-SHA256 and the envelope carries the payload and the
signature as base64. The private key never enters the repository; CI reads it
from the UPDATE_SIGNING_KEY_PEM secret.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_CERTIFICATE = REPO_ROOT / "app" / "backend" / "qt-update-signing.pem"

KEY_ID = "qt-update-2026"
MANIFEST_NAME = "moonlight-vplus-update.json"
SUMS_NAME = "SHA256SUMS.txt"
SCHEMA = 1

# Only stable tags become a manifest. The client parses the version the same
# way it parses GitHub release tags, so anything more exotic is rejected here.
TAG_RE = re.compile(r"^v?(\d+\.\d+\.\d+)$")
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")

# (asset key, filename prefix, filename suffix). The version goes in between.
ASSETS = (
    ("win-x86_64-setup", "Moonlight-VPlus-Setup-", ".exe"),
    ("win-x86_64-portable", "Moonlight-VPlus-Portable-x64-", ".zip"),
    ("win-aarch64-portable", "Moonlight-VPlus-Portable-arm64-", ".zip"),
    ("macos-universal", "Moonlight-VPlus-", "-universal.dmg"),
    ("linux-x86_64-appimage", "Moonlight-VPlus-", "-x86_64.AppImage"),
    ("linux-aarch64-appimage", "Moonlight-VPlus-", "-aarch64.AppImage"),
    ("steamlink", "Moonlight-VPlus-SteamLink-", ".zip"),
)

PATH_ARGUMENTS = frozenset(
    ("assets_dir", "signing_key", "certificate", "release_assets_json", "manifest")
)


class ManifestError(Exception):
    """A problem with the release or the manifest that must stop publishing."""


def version_from_tag(tag: str) -> str:
    match = TAG_RE.match(tag.strip())
    if not match:
        raise ManifestError(
            f"'{tag}' is not a stable release tag; the update manifest is only "
            "published for tags like v6.5.12"
        )
    return match.group(1)


def asset_name(prefix: str, version: str, suffix: str) -> str:
    return f"{prefix}{version}{suffix}"


def find_assets(assets_dir: Path, version: str) -> dict[str, Path]:
    """Locate each expected package below assets_dir.

    download-artifact extracts every artifact into its own subdirectory, so the
    search is recursive. The filenames embed the version, which is what
    guarantees the manifest describes packages built from this very tag.
    """
    found: dict[str, Path] = {}
    problems: list[str] = []
    for key, prefix, suffix in ASSETS:
        name = asset_name(prefix, version, suffix)
        matches = sorted(path for path in assets_dir.rglob(name) if path.is_file())
        if len(matches) == 1:
            found[key] = matches[0]
        elif not matches:
            problems.append(f"missing: {name}")
        else:
            problems.append("ambiguous: " + ", ".join(str(path) for path in matches))
    if problems:
        raise ManifestError(
            f"cannot find the release packages for version {version} under {assets_dir}:\n  "
            + "\n  ".join(problems)
        )
    return found


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def run_openssl(*args: str) -> bytes:
    openssl = shutil.which("openssl")
    if not openssl:
        raise ManifestError("the openssl command is required but was not found on PATH")
    result = subprocess.run([openssl, *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != 0:
        # `dgst -verify` reports a bad signature on stdout, other failures on stderr.
        detail = (result.stdout.decode("utf-8", "replace").strip()
                  or result.stderr.decode("utf-8", "replace").strip())
        raise ManifestError(f"openssl {args[0]} failed: {detail}")
    return result.stdout


def public_key_of(certificate: Path) -> bytes:
    return run_openssl("x509", "-in", str(certificate), "-pubkey", "-noout")


def check_signing_key(signing_key: Path, certificate: Path) -> None:
    """Refuse to sign with a key the published certificate does not belong to."""
    key_public = run_openssl("pkey", "-in", str(signing_key), "-pubout")
    if key_public != public_key_of(certificate):
        raise ManifestError(
            "the signing key does not match the published certificate "
            f"({certificate}); refusing to produce a manifest no client would accept"
        )


def sign_payload(payload: bytes, signing_key: Path, certificate: Path) -> bytes:
    with tempfile.TemporaryDirectory(prefix="moonlight-manifest-") as work:
        work_dir = Path(work)
        payload_path = work_dir / "payload.json"
        signature_path = work_dir / "payload.sig"
        public_key_path = work_dir / "public-key.pem"
        payload_path.write_bytes(payload)
        public_key_path.write_bytes(public_key_of(certificate))
        run_openssl(
            "dgst", "-sha256", "-sign", str(signing_key),
            "-out", str(signature_path), str(payload_path),
        )
        # The signature is checked with nothing but what clients have: the certificate.
        run_openssl(
            "dgst", "-sha256", "-verify", str(public_key_path),
            "-signature", str(signature_path), str(payload_path),
        )
        return signature_path.read_bytes()


def validate_payload(payload: object) -> dict:
    if not isinstance(payload, dict):
        raise ManifestError("manifest payload is not a JSON object")
    if payload.get("schema") != SCHEMA:
        raise ManifestError(f"unsupported manifest schema: {payload.get('schema')!r}")
    version = payload.get("version")
    if not isinstance(version, str) or not TAG_RE.match(version):
        raise ManifestError(f"invalid manifest version: {version!r}")
    assets = payload.get("assets")
    if not isinstance(assets, dict) or not assets:
        raise ManifestError("manifest payload has no assets")
    for key, asset in assets.items():
        valid = (
            isinstance(asset, dict)
            and isinstance(asset.get("name"), str) and NAME_RE.match(asset["name"])
            and type(asset.get("size")) is int and asset["size"] > 0
            and isinstance(asset.get("sha256"), str) and SHA256_RE.match(asset["sha256"])
            and isinstance(asset.get("url"), str) and asset["url"].startswith("https://")
        )
        if not valid:
            raise ManifestError(f"invalid manifest asset: {key}")
    return payload


def verify_manifest(manifest: bytes, certificate: Path) -> dict:
    """Return the payload of a manifest whose signature the certificate accepts."""
    try:
        envelope = json.loads(manifest.decode("utf-8"))
        payload_bytes = base64.b64decode(envelope["payload"], validate=True)
        signature = base64.b64decode(envelope["signature"], validate=True)
    except (ValueError, KeyError, TypeError) as error:
        raise ManifestError(f"malformed update manifest: {error}") from error
    if envelope.get("key_id") != KEY_ID:
        raise ManifestError(f"manifest was signed with key {envelope.get('key_id')!r}, not {KEY_ID}")

    with tempfile.TemporaryDirectory(prefix="moonlight-manifest-") as work:
        work_dir = Path(work)
        payload_path = work_dir / "payload.json"
        signature_path = work_dir / "payload.sig"
        payload_path.write_bytes(payload_bytes)
        signature_path.write_bytes(signature)
        public_key_path = work_dir / "public-key.pem"
        public_key_path.write_bytes(public_key_of(certificate))
        # The signature is checked with nothing but what clients have: the certificate.
        run_openssl(
            "dgst", "-sha256", "-verify", str(public_key_path),
            "-signature", str(signature_path), str(payload_path),
        )

    try:
        return validate_payload(json.loads(payload_bytes.decode("utf-8")))
    except ValueError as error:
        raise ManifestError(f"malformed update manifest: {error}") from error


def normalize_published_at(value: str) -> str:
    text = value.strip()
    if text.endswith(("Z", "z")):
        text = text[:-1] + "+00:00"
    try:
        parsed = datetime.fromisoformat(text)
    except ValueError as error:
        raise ManifestError(f"not an ISO 8601 timestamp: {value!r}") from error
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=timezone.utc)
    return parsed.astimezone(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def load_release_assets(path: Path) -> list:
    """Accept either `gh release view --json assets` output or its assets list."""
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except ValueError as error:
        raise ManifestError(f"{path} is not valid JSON: {error}") from error
    assets = document.get("assets") if isinstance(document, dict) else document
    if not isinstance(assets, list):
        raise ManifestError(f"{path} does not contain a list of release assets")
    return [asset for asset in assets if isinstance(asset, dict)]


def command_check_uploaded(args: argparse.Namespace) -> int:
    version = version_from_tag(args.tag)
    local = find_assets(Path(args.assets_dir), version)
    uploaded = {
        asset.get("name"): asset
        for asset in load_release_assets(Path(args.release_assets_json))
    }

    problems = []
    for key, prefix, suffix in ASSETS:
        name = asset_name(prefix, version, suffix)
        remote = uploaded.get(name)
        if remote is None:
            problems.append(f"{name}: not on the release")
            continue
        if remote.get("state") != "uploaded":
            problems.append(f"{name}: state is {remote.get('state')!r}, not 'uploaded'")
        local_size = local[key].stat().st_size
        if remote.get("size") != local_size:
            problems.append(f"{name}: release size is {remote.get('size')!r}, local is {local_size}")
        local_digest = "sha256:" + sha256_of(local[key])
        if remote.get("digest") != local_digest:
            problems.append(f"{name}: release digest is {remote.get('digest')!r}, local is {local_digest}")

    if problems:
        raise ManifestError(
            "release packages are not ready for the update manifest:\n  " + "\n  ".join(problems)
        )
    print(f"All {len(ASSETS)} packages are uploaded and match the local files")
    return 0


def command_build(args: argparse.Namespace) -> int:
    version = version_from_tag(args.tag)
    tag = args.tag.strip()
    if not REPO_RE.match(args.repo):
        raise ManifestError(f"not an owner/repository slug: {args.repo!r}")
    if args.published_at:
        published_at = normalize_published_at(args.published_at)
    else:
        published_at = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    local = find_assets(Path(args.assets_dir), version)
    check_signing_key(Path(args.signing_key), Path(args.certificate))

    assets = {}
    for key, prefix, suffix in ASSETS:
        path = local[key]
        assets[key] = {
            "name": path.name,
            "size": path.stat().st_size,
            "sha256": sha256_of(path),
            "url": f"https://github.com/{args.repo}/releases/download/{tag}/{path.name}",
        }

    payload = {
        "schema": SCHEMA,
        "version": version,
        "published_at": published_at,
        "notes_url": f"https://github.com/{args.repo}/releases/tag/{tag}",
        "assets": assets,
    }
    payload_bytes = (json.dumps(payload, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
    signature = sign_payload(payload_bytes, Path(args.signing_key), Path(args.certificate))

    envelope = {
        "key_id": KEY_ID,
        "payload": base64.b64encode(payload_bytes).decode("ascii"),
        "signature": base64.b64encode(signature).decode("ascii"),
    }
    sums = "".join(f"{asset['sha256']}  {asset['name']}\n" for asset in assets.values())

    output_dir = Path(args.output_dir)
    output_dir.mkdir(parents=True, exist_ok=True)
    (output_dir / SUMS_NAME).write_text(sums, encoding="utf-8")
    (output_dir / MANIFEST_NAME).write_text(json.dumps(envelope, indent=2) + "\n", encoding="utf-8")

    verify_manifest((output_dir / MANIFEST_NAME).read_bytes(), Path(args.certificate))
    print(f"Signed update manifest for {tag} with key {KEY_ID} ({len(assets)} packages)")
    return 0


def command_verify(args: argparse.Namespace) -> int:
    version = version_from_tag(args.tag)
    payload = verify_manifest(Path(args.manifest).read_bytes(), Path(args.certificate))
    if payload["version"] != version:
        raise ManifestError(
            f"manifest describes version {payload['version']}, "
            f"expected {version} from tag {args.tag}"
        )
    print(f"Update manifest is signed correctly and describes version {version}")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)

    check = commands.add_parser(
        "check-uploaded", help="compare the release with the local packages"
    )
    check.add_argument("--tag", required=True, help="release tag, e.g. v6.5.12")
    check.add_argument("--assets-dir", required=True, help="directory holding the build artifacts")
    check.add_argument(
        "--release-assets-json", required=True, help="output of `gh release view --json assets`"
    )
    check.set_defaults(handler=command_check_uploaded)

    build = commands.add_parser(
        "build", help="write SHA256SUMS.txt and the signed update manifest"
    )
    build.add_argument("--tag", required=True, help="release tag, e.g. v6.5.12")
    build.add_argument("--assets-dir", required=True, help="directory holding the build artifacts")
    build.add_argument("--repo", required=True, help="owner/repository of the release")
    build.add_argument("--signing-key", required=True, help="private key PEM; never commit this")
    build.add_argument("--certificate", default=str(DEFAULT_CERTIFICATE), help="public certificate PEM")
    build.add_argument("--output-dir", required=True, help="where to write the two output files")
    build.add_argument("--published-at", help="release time, ISO 8601; defaults to now")
    build.set_defaults(handler=command_build)

    verify = commands.add_parser("verify", help="check a signed manifest")
    verify.add_argument("--manifest", required=True, help="moonlight-vplus-update.json to check")
    verify.add_argument("--certificate", default=str(DEFAULT_CERTIFICATE), help="public certificate PEM")
    verify.add_argument("--tag", required=True, help="release tag the manifest must describe")
    verify.set_defaults(handler=command_verify)

    args = parser.parse_args(argv)
    try:
        for name, value in vars(args).items():
            if name in PATH_ARGUMENTS and not Path(value).exists():
                raise ManifestError(f"--{name.replace('_', '-')} does not exist: {value}")
        return args.handler(args)
    except ManifestError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
