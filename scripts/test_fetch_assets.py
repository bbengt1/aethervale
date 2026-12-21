#!/usr/bin/env python3
"""Offline unit tests for scripts/fetch_assets.py (ADR-0012 Phase 11C)."""

from __future__ import annotations

import hashlib
import io
import json
import pathlib
import sys
import tarfile
import tempfile
import unittest
import zipfile


REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "scripts"))

import fetch_assets  # noqa: E402


def _write_manifest(path: pathlib.Path, packs: list[dict]) -> pathlib.Path:
    manifest = {"schema_version": 1, "packs": packs}
    path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return path


class TestFetchAssets(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_root = pathlib.Path(self._tmp.name)
        (self.tmp_root / "client-ue" / "Content").mkdir(parents=True)
        self.archives_dir = self.tmp_root / "archives"
        self.archives_dir.mkdir()

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _make_zip(self, name: str, entries: list[tuple[str, bytes, int | None]]) -> tuple[pathlib.Path, str, int]:
        archive = self.archives_dir / name
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for entry_name, payload, ext_attr in entries:
                zi = zipfile.ZipInfo(entry_name)
                if ext_attr is not None:
                    zi.external_attr = ext_attr
                zf.writestr(zi, payload)
        sha, size = fetch_assets.sha256_file(archive)
        return archive, sha, size

    def _make_targz(self, name: str, members: list[tuple[str, bytes | None, str | None]]) -> tuple[pathlib.Path, str, int]:
        archive = self.archives_dir / name
        with tarfile.open(archive, "w:gz") as tf:
            for entry_name, payload, symlink_target in members:
                ti = tarfile.TarInfo(name=entry_name)
                if symlink_target is not None:
                    ti.type = tarfile.SYMTYPE
                    ti.linkname = symlink_target
                    tf.addfile(ti)
                else:
                    assert payload is not None
                    ti.size = len(payload)
                    tf.addfile(ti, io.BytesIO(payload))
        sha, size = fetch_assets.sha256_file(archive)
        return archive, sha, size

    def test_ci_skip_exits_zero_without_network(self) -> None:
        rc = fetch_assets.main(["--ci-skip", "--manifest", str(self.tmp_root / "nonexistent.json")])
        self.assertEqual(rc, 0)

    def test_real_repo_asset_manifest_is_valid(self) -> None:
        manifest_path = REPO_ROOT / "client-ue" / "Content" / "asset_manifest.json"
        data = fetch_assets.load_and_validate_manifest(manifest_path, REPO_ROOT)
        self.assertEqual(data["schema_version"], 1)
        pack_ids = {p["id"] for p in data["packs"]}
        self.assertIn("zone1-terrain-pbr-2k", pack_ids)
        self.assertIn("zone1-props-3d-lods", pack_ids)

    def test_zip_fetch_verify_skip_and_tamper_detection(self) -> None:
        archive, sha, size = self._make_zip(
            "terrain.zip",
            [
                ("T_Terrain_Grass_BC.png", b"fake-png-grass", None),
                ("sub/T_Terrain_Rock_N.png", b"fake-png-rock", None),
            ],
        )
        manifest = _write_manifest(
            self.tmp_root / "manifest.json",
            [
                {
                    "id": "test-terrain-pack",
                    "version": "1.0.0",
                    "format": "zip",
                    "url": archive.as_uri(),
                    "sha256": sha,
                    "bytes": size,
                    "extract_to": "client-ue/Content/Environment/Terrain/Textures",
                    "license": "CC0-1.0",
                }
            ],
        )

        # Before install, --verify must fail non-zero.
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest), "--verify"])
        self.assertNotEqual(rc, 0)

        # Fetch + verify + extract succeeds.
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
        self.assertEqual(rc, 0)

        extracted_file = self.tmp_root / "client-ue/Content/Environment/Terrain/Textures/T_Terrain_Grass_BC.png"
        self.assertEqual(extracted_file.read_bytes(), b"fake-png-grass")

        # --verify now passes.
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest), "--verify"])
        self.assertEqual(rc, 0)

        # Second fetch skips cleanly without error.
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
        self.assertEqual(rc, 0)

        # Tampering with an extracted file causes --verify to fail non-zero.
        extracted_file.write_bytes(b"TAMPERED-CONTENT")
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest), "--verify"])
        self.assertNotEqual(rc, 0)

        # Deleting an extracted file also causes --verify to fail non-zero.
        extracted_file.unlink()
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest), "--verify"])
        self.assertNotEqual(rc, 0)

    def test_targz_fetch_and_verify(self) -> None:
        archive, sha, size = self._make_targz(
            "props.tar.gz",
            [("SM_Boulder.uasset", b"uasset-bytes-1234", None)],
        )
        manifest = _write_manifest(
            self.tmp_root / "manifest_tar.json",
            [
                {
                    "id": "test-props-pack",
                    "version": "1.2.0",
                    "format": "tar.gz",
                    "url": archive.as_uri(),
                    "sha256": sha,
                    "bytes": size,
                    "extract_to": "client-ue/Content/Props",
                    "license": "MIT",
                }
            ],
        )
        self.assertEqual(
            fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)]),
            0,
        )
        self.assertEqual(
            fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest), "--verify"]),
            0,
        )

    def test_sha256_mismatch_fails_before_extraction(self) -> None:
        archive, _sha, size = self._make_zip("badhash.zip", [("good.txt", b"hello", None)])
        bad_sha = hashlib.sha256(b"different").hexdigest()
        manifest = _write_manifest(
            self.tmp_root / "manifest_badsha.json",
            [
                {
                    "id": "bad-sha-pack",
                    "version": "1.0.0",
                    "format": "zip",
                    "url": archive.as_uri(),
                    "sha256": bad_sha,
                    "bytes": size,
                    "extract_to": "client-ue/Content/Props",
                    "license": "CC0-1.0",
                }
            ],
        )
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
        self.assertNotEqual(rc, 0)
        self.assertFalse((self.tmp_root / "client-ue/Content/Props/good.txt").exists())

    def test_zip_slip_traversal_and_absolute_paths_rejected(self) -> None:
        for evil_name in ("../escape.txt", "nested/../../escape.txt", "/tmp/evil.txt", "C:/evil.txt"):
            archive, sha, size = self._make_zip(
                f"evil_{abs(hash(evil_name))}.zip",
                [(evil_name, b"pwned", None)],
            )
            manifest = _write_manifest(
                self.tmp_root / "manifest_evil_zip.json",
                [
                    {
                        "id": "evil-zip-pack",
                        "version": "1.0.0",
                        "format": "zip",
                        "url": archive.as_uri(),
                        "sha256": sha,
                        "bytes": size,
                        "extract_to": "client-ue/Content/Props",
                        "license": "CC0-1.0",
                    }
                ],
            )
            rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
            self.assertNotEqual(rc, 0, f"Expected rejection for zip entry {evil_name!r}")
            self.assertFalse((self.tmp_root / "client-ue/Content/escape.txt").exists())

    def test_zip_symlink_rejected(self) -> None:
        symlink_attr = (0o120777 << 16)
        archive, sha, size = self._make_zip(
            "symlink.zip",
            [("bad_link", b"/etc/passwd", symlink_attr)],
        )
        manifest = _write_manifest(
            self.tmp_root / "manifest_zip_sym.json",
            [
                {
                    "id": "zip-sym-pack",
                    "version": "1.0.0",
                    "format": "zip",
                    "url": archive.as_uri(),
                    "sha256": sha,
                    "bytes": size,
                    "extract_to": "client-ue/Content/Props",
                    "license": "CC0-1.0",
                }
            ],
        )
        rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
        self.assertNotEqual(rc, 0)

    def test_tar_traversal_absolute_and_symlink_escape_rejected(self) -> None:
        cases = [
            ("../escape.txt", b"pwned", None),
            ("/etc/evil.txt", b"pwned", None),
            ("link_out", None, "../../outside.txt"),
            ("abs_link", None, "/etc/passwd"),
        ]
        for idx, member in enumerate(cases):
            archive, sha, size = self._make_targz(f"evil_tar_{idx}.tar.gz", [member])
            manifest = _write_manifest(
                self.tmp_root / f"manifest_evil_tar_{idx}.json",
                [
                    {
                        "id": f"evil-tar-{idx}",
                        "version": "1.0.0",
                        "format": "tar.gz",
                        "url": archive.as_uri(),
                        "sha256": sha,
                        "bytes": size,
                        "extract_to": "client-ue/Content/Props",
                        "license": "CC0-1.0",
                    }
                ],
            )
            rc = fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(manifest)])
            self.assertNotEqual(rc, 0, f"Expected rejection for tar member {member!r}")

    def test_extract_to_outside_content_and_bad_license_rejected(self) -> None:
        archive, sha, size = self._make_zip("ok.zip", [("a.txt", b"ok", None)])

        # extract_to escaping client-ue/Content/
        m1 = _write_manifest(
            self.tmp_root / "m_outside.json",
            [
                {
                    "id": "escape-root",
                    "version": "1.0.0",
                    "format": "zip",
                    "url": archive.as_uri(),
                    "sha256": sha,
                    "bytes": size,
                    "extract_to": "server/src",
                    "license": "CC0-1.0",
                }
            ],
        )
        self.assertNotEqual(
            fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(m1)]),
            0,
        )

        # Disallowed license
        m2 = _write_manifest(
            self.tmp_root / "m_lic.json",
            [
                {
                    "id": "bad-lic",
                    "version": "1.0.0",
                    "format": "zip",
                    "url": archive.as_uri(),
                    "sha256": sha,
                    "bytes": size,
                    "extract_to": "client-ue/Content/Props",
                    "license": "Fab-Standard-EULA",
                }
            ],
        )
        self.assertNotEqual(
            fetch_assets.main(["--repo-root", str(self.tmp_root), "--manifest", str(m2)]),
            0,
        )


if __name__ == "__main__":
    unittest.main()
