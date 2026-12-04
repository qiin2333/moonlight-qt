import base64
import contextlib
import hashlib
import importlib.util
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path


SCRIPT_PATH = Path(__file__).resolve().parents[2] / "scripts" / "build-update-manifest.py"
SPEC = importlib.util.spec_from_file_location("build_update_manifest", SCRIPT_PATH)
assert SPEC is not None and SPEC.loader is not None
build_update_manifest = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build_update_manifest)

TAG = "v6.5.12"
VERSION = "6.5.12"
REPO = "qiin2333/moonlight-qt"

# (asset key, filename). The order is the order the manifest lists them in.
PACKAGES = (
    ("win-x86_64-setup", "Moonlight-VPlus-Setup-6.5.12.exe"),
    ("win-x86_64-portable", "Moonlight-VPlus-Portable-x64-6.5.12.zip"),
    ("win-aarch64-portable", "Moonlight-VPlus-Portable-arm64-6.5.12.zip"),
    ("macos-universal", "Moonlight-VPlus-6.5.12-universal.dmg"),
    ("linux-x86_64-appimage", "Moonlight-VPlus-6.5.12-x86_64.AppImage"),
    ("linux-aarch64-appimage", "Moonlight-VPlus-6.5.12-aarch64.AppImage"),
    ("steamlink", "Moonlight-VPlus-SteamLink-6.5.12.zip"),
)


def openssl(*args: str) -> bytes:
    result = subprocess.run(["openssl", *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    assert result.returncode == 0, result.stderr.decode("utf-8", "replace")
    return result.stdout


def package_content(name: str) -> bytes:
    # Distinct, deterministic bytes for every package.
    return hashlib.sha256(name.encode()).digest() * 257


class UpdateManifestTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.keys = tempfile.TemporaryDirectory(prefix="update-manifest-keys-")
        keys = Path(cls.keys.name)
        cls.key = keys / "signing-key.pem"
        cls.certificate = keys / "signing-cert.pem"
        cls.other_key = keys / "other-key.pem"
        cls.other_certificate = keys / "other-cert.pem"
        for key, certificate in ((cls.key, cls.certificate), (cls.other_key, cls.other_certificate)):
            openssl(
                "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                "-subj", "/CN=update manifest test",
                "-keyout", str(key), "-out", str(certificate),
            )

    @classmethod
    def tearDownClass(cls) -> None:
        cls.keys.cleanup()

    def setUp(self) -> None:
        self.work = tempfile.TemporaryDirectory(prefix="update-manifest-")
        self.addCleanup(self.work.cleanup)
        self.root = Path(self.work.name)
        self.assets = self.root / "artifacts"
        self.output = self.root / "out"

    def write_packages(self, version: str = VERSION, skip: str = "") -> dict:
        """Lay packages out the way download-artifact does: one directory per artifact."""
        contents = {}
        for index, (_, name) in enumerate(PACKAGES):
            name = name.replace(VERSION, version)
            if name == skip:
                continue
            contents[name] = package_content(name)
            path = self.assets / f"artifact-{index}" / name
            path.parent.mkdir(parents=True)
            path.write_bytes(contents[name])
        return contents

    def run_tool(self, *args: str) -> str:
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            status = build_update_manifest.main(list(args))
        self.assertEqual(status, 0, stderr.getvalue())
        return stdout.getvalue()

    def run_tool_expecting_error(self, *args: str) -> str:
        stdout, stderr = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
            status = build_update_manifest.main(list(args))
        self.assertEqual(status, 1, stdout.getvalue())
        self.assertTrue(stderr.getvalue().startswith("error: "), stderr.getvalue())
        return stderr.getvalue()

    def build(self, *extra: str) -> None:
        self.run_tool(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.key), "--certificate", str(self.certificate),
            "--output-dir", str(self.output), *extra,
        )

    def envelope_of(self, path: Path) -> dict:
        return json.loads(path.read_text(encoding="utf-8"))

    def signed_envelope(self, payload: object, key: Path, key_id: str = "qt-update-2026") -> bytes:
        """Sign without the tool under test, so the tests do not vouch for it."""
        work = self.root / "signing"
        work.mkdir(exist_ok=True)
        payload_bytes = (json.dumps(payload, indent=2) + "\n").encode("utf-8")
        (work / "payload.json").write_bytes(payload_bytes)
        openssl("dgst", "-sha256", "-sign", str(key), "-out", str(work / "sig"), str(work / "payload.json"))
        return json.dumps({
            "key_id": key_id,
            "payload": base64.b64encode(payload_bytes).decode("ascii"),
            "signature": base64.b64encode((work / "sig").read_bytes()).decode("ascii"),
        }).encode("utf-8")

    # ---- build -------------------------------------------------------------

    def test_build_writes_a_signed_manifest_and_sums(self) -> None:
        contents = self.write_packages()
        self.build()

        manifest_path = self.output / "moonlight-vplus-update.json"
        envelope = self.envelope_of(manifest_path)
        self.assertEqual(envelope["key_id"], "qt-update-2026")

        # The signature must verify against the certificate alone.
        payload_bytes = base64.b64decode(envelope["payload"], validate=True)
        (self.root / "payload.json").write_bytes(payload_bytes)
        (self.root / "sig").write_bytes(base64.b64decode(envelope["signature"], validate=True))
        (self.root / "public.pem").write_bytes(
            openssl("x509", "-in", str(self.certificate), "-pubkey", "-noout")
        )
        openssl(
            "dgst", "-sha256", "-verify", str(self.root / "public.pem"),
            "-signature", str(self.root / "sig"), str(self.root / "payload.json"),
        )

        # The signed bytes are exactly the payload the tool validated.
        payload = json.loads(payload_bytes)
        self.assertEqual(payload["schema"], 1)
        self.assertEqual(payload["version"], VERSION)
        self.assertRegex(payload["published_at"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertEqual(
            payload["notes_url"], f"https://github.com/{REPO}/releases/tag/{TAG}"
        )
        self.assertEqual(list(payload["assets"]), [key for key, _ in PACKAGES])
        for key, name in PACKAGES:
            self.assertEqual(
                payload["assets"][key],
                {
                    "name": name,
                    "size": len(contents[name]),
                    "sha256": hashlib.sha256(contents[name]).hexdigest(),
                    "url": f"https://github.com/{REPO}/releases/download/{TAG}/{name}",
                },
            )

        sums = (self.output / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
        self.assertEqual(
            sums,
            [f"{hashlib.sha256(contents[name]).hexdigest()}  {name}" for _, name in PACKAGES],
        )

        self.run_tool(
            "verify", "--manifest", str(manifest_path), "--certificate", str(self.certificate),
            "--tag", TAG,
        )

    def test_build_fails_when_a_package_is_missing(self) -> None:
        self.write_packages(skip="Moonlight-VPlus-SteamLink-6.5.12.zip")

        error = self.run_tool_expecting_error(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.key), "--certificate", str(self.certificate),
            "--output-dir", str(self.output),
        )

        self.assertIn("missing: Moonlight-VPlus-SteamLink-6.5.12.zip", error)
        self.assertFalse(self.output.exists())

    def test_build_fails_when_a_package_was_built_from_another_version(self) -> None:
        self.write_packages(version="6.5.99")

        error = self.run_tool_expecting_error(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.key), "--certificate", str(self.certificate),
            "--output-dir", str(self.output),
        )

        self.assertIn("missing: Moonlight-VPlus-Setup-6.5.12.exe", error)
        self.assertFalse(self.output.exists())

    def test_build_fails_when_a_package_exists_twice(self) -> None:
        self.write_packages()
        twin = self.assets / "duplicate-artifact" / PACKAGES[0][1]
        twin.parent.mkdir()
        twin.write_bytes(package_content(PACKAGES[0][1]))

        error = self.run_tool_expecting_error(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.key), "--certificate", str(self.certificate),
            "--output-dir", str(self.output),
        )

        self.assertIn("ambiguous: ", error)
        self.assertFalse(self.output.exists())

    def test_build_fails_when_the_key_does_not_match_the_certificate(self) -> None:
        self.write_packages()

        error = self.run_tool_expecting_error(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.other_key), "--certificate", str(self.certificate),
            "--output-dir", str(self.output),
        )

        self.assertIn("does not match the published certificate", error)
        self.assertFalse(self.output.exists())

    def test_build_refuses_tags_that_are_not_stable_releases(self) -> None:
        self.write_packages()

        for tag in ("v6.5.12-beta", "6.5.12.1", "master"):
            with self.subTest(tag=tag):
                error = self.run_tool_expecting_error(
                    "build", "--tag", tag, "--assets-dir", str(self.assets), "--repo", REPO,
                    "--signing-key", str(self.key), "--certificate", str(self.certificate),
                    "--output-dir", str(self.output),
                )
                self.assertIn("not a stable release tag", error)
        self.assertFalse(self.output.exists())

    def test_build_normalizes_the_release_time(self) -> None:
        self.write_packages()

        self.build("--published-at", "2026-12-03T14:29:14+08:00")
        envelope = self.envelope_of(self.output / "moonlight-vplus-update.json")
        payload = json.loads(base64.b64decode(envelope["payload"]))
        self.assertEqual(payload["published_at"], "2026-12-03T06:29:14Z")

        error = self.run_tool_expecting_error(
            "build", "--tag", TAG, "--assets-dir", str(self.assets), "--repo", REPO,
            "--signing-key", str(self.key), "--certificate", str(self.certificate),
            "--output-dir", str(self.root / "elsewhere"), "--published-at", "yesterday",
        )
        self.assertIn("not an ISO 8601 timestamp", error)

    # ---- verify ------------------------------------------------------------

    def valid_payload(self) -> dict:
        name = PACKAGES[0][1]
        return {
            "schema": 1,
            "version": VERSION,
            "published_at": "2026-12-03T06:29:14Z",
            "notes_url": f"https://github.com/{REPO}/releases/tag/{TAG}",
            "assets": {
                "win-x86_64-setup": {
                    "name": name,
                    "size": 71783477,
                    "sha256": "0" * 64,
                    "url": f"https://github.com/{REPO}/releases/download/{TAG}/{name}",
                }
            },
        }

    def write_manifest(self, payload: object, key=None, key_id: str = "qt-update-2026") -> Path:
        path = self.root / "moonlight-vplus-update.json"
        path.write_bytes(self.signed_envelope(payload, key or self.key, key_id))
        return path

    def test_verify_accepts_a_manifest_signed_by_the_certificate(self) -> None:
        self.run_tool(
            "verify", "--manifest", str(self.write_manifest(self.valid_payload())),
            "--certificate", str(self.certificate), "--tag", TAG,
        )

    def test_verify_rejects_a_payload_edited_after_signing(self) -> None:
        path = self.write_manifest(self.valid_payload())
        envelope = self.envelope_of(path)
        payload = self.valid_payload()
        payload["assets"]["win-x86_64-setup"]["url"] = "https://example.invalid/payload.exe"
        envelope["payload"] = base64.b64encode(json.dumps(payload).encode("utf-8")).decode("ascii")
        path.write_text(json.dumps(envelope), encoding="utf-8")

        error = self.run_tool_expecting_error(
            "verify", "--manifest", str(path), "--certificate", str(self.certificate), "--tag", TAG,
        )

        # OpenSSL writes "Verification failure", LibreSSL "Verification Failure".
        self.assertIn("verification failure", error.lower())

    def test_verify_rejects_a_manifest_signed_by_another_key(self) -> None:
        path = self.write_manifest(self.valid_payload(), key=self.other_key)

        self.run_tool_expecting_error(
            "verify", "--manifest", str(path), "--certificate", str(self.certificate), "--tag", TAG,
        )

    def test_verify_rejects_an_unknown_key_id(self) -> None:
        path = self.write_manifest(self.valid_payload(), key_id="qt-update-1999")

        error = self.run_tool_expecting_error(
            "verify", "--manifest", str(path), "--certificate", str(self.certificate), "--tag", TAG,
        )
        self.assertIn("qt-update-1999", error)

    def test_verify_rejects_a_version_that_differs_from_the_tag(self) -> None:
        path = self.write_manifest(self.valid_payload())

        error = self.run_tool_expecting_error(
            "verify", "--manifest", str(path), "--certificate", str(self.certificate), "--tag", "v6.5.11",
        )
        self.assertIn("describes version 6.5.12, expected 6.5.11", error)

    def test_verify_rejects_schemas_it_cannot_understand(self) -> None:
        for schema in (2, "1", None):
            with self.subTest(schema=schema):
                payload = self.valid_payload()
                payload["schema"] = schema
                error = self.run_tool_expecting_error(
                    "verify", "--manifest", str(self.write_manifest(payload)),
                    "--certificate", str(self.certificate), "--tag", TAG,
                )
                self.assertIn("unsupported manifest schema", error)

    def test_verify_rejects_an_incomplete_asset(self) -> None:
        for field in ("sha256", "size", "url", "name"):
            with self.subTest(field=field):
                payload = self.valid_payload()
                del payload["assets"]["win-x86_64-setup"][field]
                error = self.run_tool_expecting_error(
                    "verify", "--manifest", str(self.write_manifest(payload)),
                    "--certificate", str(self.certificate), "--tag", TAG,
                )
                self.assertIn("invalid manifest asset", error)

    def test_verify_reports_a_malformed_envelope(self) -> None:
        for text in ("not json", "{}", '{"key_id":"qt-update-2026","payload":"!!!!","signature":""}'):
            with self.subTest(text=text):
                path = self.root / "broken.json"
                path.write_text(text, encoding="utf-8")
                self.run_tool_expecting_error(
                    "verify", "--manifest", str(path), "--certificate", str(self.certificate),
                    "--tag", TAG,
                )

    # ---- check-uploaded ----------------------------------------------------

    def release_json(self, contents: dict, path: Path) -> Path:
        """What `gh release view --json assets` reports for a fully uploaded release."""
        path.write_text(json.dumps({"assets": [
            {
                "name": name,
                "state": "uploaded",
                "size": len(content),
                "digest": "sha256:" + hashlib.sha256(content).hexdigest(),
            }
            for name, content in contents.items()
        ]}), encoding="utf-8")
        return path

    def check_uploaded(self, release_json: Path) -> str:
        return self.run_tool(
            "check-uploaded", "--tag", TAG, "--assets-dir", str(self.assets),
            "--release-assets-json", str(release_json),
        )

    def test_check_uploaded_accepts_a_release_that_matches_the_local_packages(self) -> None:
        contents = self.write_packages()
        self.check_uploaded(self.release_json(contents, self.root / "assets.json"))

        # A bare list of assets is accepted too.
        release = self.root / "assets.json"
        release.write_text(json.dumps(json.loads(release.read_text())["assets"]), encoding="utf-8")
        self.check_uploaded(release)

    def test_check_uploaded_reports_every_problem(self) -> None:
        self.write_packages()
        # (index into PACKAGES, what is wrong on the release). The rest is intact
        # and must not be reported.
        damaged = {
            0: "missing",
            1: "still uploading",
            2: "different size",
            3: "different bytes",
        }
        reported = []
        for index, (_, name) in enumerate(PACKAGES):
            kind = damaged.get(index)
            if kind == "missing":
                continue
            content = package_content(name)
            asset = {
                "name": name,
                "state": "uploaded",
                "size": len(content),
                "digest": "sha256:" + hashlib.sha256(content).hexdigest(),
            }
            if kind == "still uploading":
                asset["state"] = "starter"
            elif kind == "different size":
                asset["size"] += 1
            elif kind == "different bytes":
                asset["digest"] = "sha256:" + "0" * 64
            reported.append(asset)
        path = self.root / "assets.json"
        path.write_text(json.dumps({"assets": reported}), encoding="utf-8")

        error = self.run_tool_expecting_error(
            "check-uploaded", "--tag", TAG, "--assets-dir", str(self.assets),
            "--release-assets-json", str(path),
        )

        self.assertIn(f"{PACKAGES[0][1]}: not on the release", error)
        self.assertIn(f"{PACKAGES[1][1]}: state is 'starter', not 'uploaded'", error)
        self.assertIn(f"{PACKAGES[2][1]}: release size is", error)
        self.assertIn(f"{PACKAGES[3][1]}: release digest is 'sha256:" + "0" * 64 + "'", error)
        for _, name in PACKAGES[4:]:
            self.assertNotIn(name + ":", error)


if __name__ == "__main__":
    unittest.main()
