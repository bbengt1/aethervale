#!/usr/bin/env python3
"""Cross-platform, stdlib-only external asset-pack fetcher & verifier (ADR-0012 Phase 11C).

Downloads versioned, content-addressed CC0 / MIT / CC-BY 4.0 asset packs declared in
`client-ue/Content/asset_manifest.json`, verifies byte size and SHA-256 BEFORE extraction,
rejects archive path traversal (absolute paths, `..`, and symlinks/hardlinks), and
extracts strictly inside `client-ue/Content/`.

Modes:
    python3 scripts/fetch_assets.py                 # fetch, verify, and safely extract packs
    python3 scripts/fetch_assets.py --verify        # verify installed packs & extracted files
    python3 scripts/fetch_assets.py --ci-skip       # exit 0 immediately with zero network access
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import pathlib
import posixpath
import re
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
from typing import Any


ALLOWED_LICENSES = frozenset({"CC0-1.0", "MIT", "CC-BY-4.0"})
ALLOWED_FORMATS = frozenset({"tar.zst", "tar.gz", "tgz", "tar", "zip"})
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
RECEIPT_PREFIX = ".aethervale_pack_"
DEFAULT_REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]


class AssetPackError(RuntimeError):
    """Raised when manifest validation, download verification, or archive safety fails."""


def sha256_file(path: pathlib.Path) -> tuple[str, int]:
    """Return (hex_sha256, byte_size) for a file."""
    h = hashlib.sha256()
    total = 0
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
            total += len(chunk)
    return h.hexdigest(), total


def validate_entry_path(raw_name: str, extract_root: pathlib.Path) -> pathlib.Path:
    """Validate a single archive entry path against Zip Slip, absolute paths, and root escape."""
    if not raw_name or "\x00" in raw_name:
        raise AssetPackError(f"Invalid empty or NUL archive entry name: {raw_name!r}")

    normalized = raw_name.replace("\\", "/")

    # Reject POSIX absolute paths, Windows drive-letter paths (C:/...), and UNC paths (//...)
    if normalized.startswith("/") or re.match(r"^[A-Za-z]:", normalized):
        raise AssetPackError(f"Archive entry uses an absolute path: {raw_name!r}")

    parts = [p for p in normalized.split("/") if p not in ("", ".")]
    if any(p == ".." for p in parts):
        raise AssetPackError(f"Archive entry attempts path traversal ('..'): {raw_name!r}")

    if not parts:
        return extract_root.resolve()

    clean_rel = posixpath.normpath("/".join(parts))
    if clean_rel.startswith("..") or clean_rel.startswith("/"):
        raise AssetPackError(f"Archive entry escapes extraction root: {raw_name!r}")

    root_resolved = extract_root.resolve()
    dest = (root_resolved / pathlib.Path(*parts)).resolve()
    if dest != root_resolved and not dest.is_relative_to(root_resolved):
        raise AssetPackError(f"Archive entry resolves outside extraction root: {raw_name!r}")

    return dest


def resolve_extract_root(extract_to: str, repo_root: pathlib.Path) -> pathlib.Path:
    """Ensure extract_to resolves strictly inside <repo_root>/client-ue/Content/."""
    if not isinstance(extract_to, str) or not extract_to.strip():
        raise AssetPackError("Pack 'extract_to' must be a non-empty relative path")

    normalized = extract_to.replace("\\", "/")
    if normalized.startswith("/") or re.match(r"^[A-Za-z]:", normalized):
        raise AssetPackError(f"Pack 'extract_to' must be relative, got: {extract_to!r}")

    parts = [p for p in normalized.split("/") if p not in ("", ".")]
    if any(p == ".." for p in parts):
        raise AssetPackError(f"Pack 'extract_to' must not contain '..': {extract_to!r}")

    content_root = (repo_root / "client-ue" / "Content").resolve()
    target = (repo_root / pathlib.Path(*parts)).resolve()
    if target != content_root and not target.is_relative_to(content_root):
        raise AssetPackError(
            f"Pack 'extract_to' ({extract_to!r}) must stay inside client-ue/Content/"
        )
    return target


def load_and_validate_manifest(manifest_path: pathlib.Path, repo_root: pathlib.Path) -> dict[str, Any]:
    """Load asset_manifest.json and validate schema, licenses, hashes, and extract_to bounds."""
    if not manifest_path.is_file():
        raise AssetPackError(f"Manifest not found: {manifest_path}")

    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise AssetPackError(f"Failed to parse manifest {manifest_path}: {exc}") from exc

    if not isinstance(data, dict):
        raise AssetPackError("Manifest root must be a JSON object")
    if data.get("schema_version") != 1:
        raise AssetPackError(f"Unsupported manifest schema_version: {data.get('schema_version')!r}")

    packs = data.get("packs")
    if not isinstance(packs, list) or not packs:
        raise AssetPackError("Manifest 'packs' must be a non-empty list")

    seen_ids: set[str] = set()
    for idx, pack in enumerate(packs):
        if not isinstance(pack, dict):
            raise AssetPackError(f"Pack entry #{idx} must be a JSON object")

        pack_id = pack.get("id")
        if not isinstance(pack_id, str) or not re.match(r"^[a-z0-9][a-z0-9._-]*$", pack_id):
            raise AssetPackError(f"Invalid pack id: {pack_id!r}")
        if pack_id in seen_ids:
            raise AssetPackError(f"Duplicate pack id: {pack_id!r}")
        seen_ids.add(pack_id)

        version = pack.get("version")
        if not isinstance(version, str) or not version.strip():
            raise AssetPackError(f"Pack {pack_id!r} missing valid version")

        url = pack.get("url")
        if not isinstance(url, str) or not url.startswith(("https://", "http://", "file://")):
            raise AssetPackError(f"Pack {pack_id!r} has invalid url: {url!r}")

        sha = pack.get("sha256")
        if not isinstance(sha, str) or not SHA256_RE.match(sha):
            raise AssetPackError(f"Pack {pack_id!r} must have a 64-char lowercase hex sha256")

        byte_size = pack.get("bytes")
        if not isinstance(byte_size, int) or isinstance(byte_size, bool) or byte_size < 0:
            raise AssetPackError(f"Pack {pack_id!r} 'bytes' must be a non-negative integer")

        fmt = pack.get("format")
        if fmt is not None and fmt not in ALLOWED_FORMATS:
            raise AssetPackError(f"Pack {pack_id!r} has unsupported archive format: {fmt!r}")

        lic = pack.get("license")
        if lic not in ALLOWED_LICENSES:
            raise AssetPackError(
                f"Pack {pack_id!r} license {lic!r} is not in allowed set {sorted(ALLOWED_LICENSES)}"
            )

        resolve_extract_root(pack.get("extract_to", ""), repo_root)

    return data


def receipt_path_for(extract_root: pathlib.Path, pack_id: str) -> pathlib.Path:
    return extract_root / f"{RECEIPT_PREFIX}{pack_id}.json"


def verify_installed_pack(pack: dict[str, Any], repo_root: pathlib.Path) -> tuple[bool, str]:
    """Verify an installed pack's receipt and every extracted file's SHA-256 and byte size."""
    pack_id = pack["id"]
    extract_root = resolve_extract_root(pack["extract_to"], repo_root)
    receipt_file = receipt_path_for(extract_root, pack_id)

    if not receipt_file.is_file():
        return False, f"Pack {pack_id!r} not installed (missing receipt {receipt_file})"

    try:
        receipt = json.loads(receipt_file.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return False, f"Pack {pack_id!r} has unreadable receipt: {exc}"

    if receipt.get("id") != pack_id or receipt.get("version") != pack["version"]:
        return False, f"Pack {pack_id!r} version mismatch in receipt"
    if receipt.get("sha256") != pack["sha256"]:
        return False, f"Pack {pack_id!r} archive SHA-256 mismatch vs manifest"
    if pack["bytes"] > 0 and receipt.get("bytes") != pack["bytes"]:
        return False, f"Pack {pack_id!r} archive byte size mismatch vs manifest"

    files = receipt.get("files")
    if not isinstance(files, dict) or not files:
        return False, f"Pack {pack_id!r} receipt lists no extracted files"

    for rel_path, meta in files.items():
        try:
            dest = validate_entry_path(rel_path, extract_root)
        except AssetPackError as exc:
            return False, f"Pack {pack_id!r} receipt path invalid: {exc}"
        if not dest.is_file() or dest.is_symlink():
            return False, f"Pack {pack_id!r} missing extracted file: {rel_path}"
        actual_sha, actual_size = sha256_file(dest)
        if actual_sha != meta.get("sha256") or actual_size != meta.get("bytes"):
            return False, f"Pack {pack_id!r} tampered or corrupted file: {rel_path}"

    return True, f"Pack {pack_id!r} v{pack['version']} verified ({len(files)} file(s))"


def detect_archive_format(pack: dict[str, Any], archive_path: pathlib.Path) -> str:
    fmt = pack.get("format")
    if isinstance(fmt, str) and fmt in ALLOWED_FORMATS:
        return fmt
    lower = archive_path.name.lower()
    if lower.endswith(".tar.zst"):
        return "tar.zst"
    if lower.endswith(".tar.gz") or lower.endswith(".tgz"):
        return "tar.gz"
    if lower.endswith(".tar"):
        return "tar"
    if lower.endswith(".zip"):
        return "zip"
    raise AssetPackError(f"Cannot determine archive format for {archive_path.name!r}")


def _extract_zip_safely(archive_path: pathlib.Path, extract_root: pathlib.Path) -> dict[str, dict[str, Any]]:
    extracted: dict[str, dict[str, Any]] = {}
    with zipfile.ZipFile(archive_path, "r") as zf:
        infos = zf.infolist()
        # Pass 1: validate ALL entries before writing anything to disk.
        validated: list[tuple[zipfile.ZipInfo, pathlib.Path]] = []
        for info in infos:
            # Reject Unix symlinks encoded in zip external_attr
            unix_mode = (info.external_attr >> 16) & 0xFFFF
            if stat.S_ISLNK(unix_mode):
                raise AssetPackError(f"Zip archive contains forbidden symlink entry: {info.filename!r}")
            dest = validate_entry_path(info.filename, extract_root)
            validated.append((info, dest))

        # Pass 2: write validated entries safely.
        extract_root.mkdir(parents=True, exist_ok=True)
        for info, dest in validated:
            if info.is_dir():
                dest.mkdir(parents=True, exist_ok=True)
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info, "r") as src, dest.open("wb") as dst:
                shutil.copyfileobj(src, dst)
            rel = dest.relative_to(extract_root.resolve()).as_posix()
            f_sha, f_bytes = sha256_file(dest)
            extracted[rel] = {"sha256": f_sha, "bytes": f_bytes}
    return extracted


def _extract_tar_obj_safely(tf: tarfile.TarFile, extract_root: pathlib.Path) -> dict[str, dict[str, Any]]:
    extracted: dict[str, dict[str, Any]] = {}
    members = tf.getmembers()

    # Pass 1: validate ALL members before writing anything.
    validated: list[tuple[tarfile.TarInfo, pathlib.Path]] = []
    for member in members:
        if member.issym() or member.islnk():
            raise AssetPackError(
                f"Tar archive contains forbidden symlink/hardlink entry: {member.name!r} -> {member.linkname!r}"
            )
        if not (member.isdir() or member.isreg()):
            raise AssetPackError(f"Tar archive contains unsupported special entry: {member.name!r}")
        dest = validate_entry_path(member.name, extract_root)
        validated.append((member, dest))

    # Pass 2: extract validated regular files and directories.
    extract_root.mkdir(parents=True, exist_ok=True)
    for member, dest in validated:
        if member.isdir():
            dest.mkdir(parents=True, exist_ok=True)
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        src = tf.extractfile(member)
        if src is None:
            raise AssetPackError(f"Failed to read tar member: {member.name!r}")
        with src, dest.open("wb") as dst:
            shutil.copyfileobj(src, dst)
        rel = dest.relative_to(extract_root.resolve()).as_posix()
        f_sha, f_bytes = sha256_file(dest)
        extracted[rel] = {"sha256": f_sha, "bytes": f_bytes}
    return extracted


def _extract_tar_zst_safely(archive_path: pathlib.Path, extract_root: pathlib.Path) -> dict[str, dict[str, Any]]:
    # Python 3.14+ includes stdlib compression.zstd; on older Python 3.x fall back to zstd CLI.
    try:
        from compression import zstd  # type: ignore[import-not-found]
        raw_tar = zstd.decompress(archive_path.read_bytes())
        with tarfile.open(fileobj=io.BytesIO(raw_tar), mode="r:") as tf:
            return _extract_tar_obj_safely(tf, extract_root)
    except ImportError:
        zstd_bin = shutil.which("zstd")
        if not zstd_bin:
            raise AssetPackError(
                "Cannot extract .tar.zst archive: neither Python compression.zstd nor 'zstd' CLI is available"
            )
        proc = subprocess.run(
            [zstd_bin, "-dc", str(archive_path)],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if proc.returncode != 0:
            raise AssetPackError(f"zstd decompression failed: {proc.stderr.decode('utf-8', 'replace')}")
        with tarfile.open(fileobj=io.BytesIO(proc.stdout), mode="r:") as tf:
            return _extract_tar_obj_safely(tf, extract_root)


def extract_archive_safely(
    archive_path: pathlib.Path,
    archive_format: str,
    extract_root: pathlib.Path,
) -> dict[str, dict[str, Any]]:
    if archive_format == "zip":
        return _extract_zip_safely(archive_path, extract_root)
    if archive_format in ("tar.gz", "tgz", "tar"):
        mode = "r:gz" if archive_format in ("tar.gz", "tgz") else "r:"
        with tarfile.open(archive_path, mode=mode) as tf:
            return _extract_tar_obj_safely(tf, extract_root)
    if archive_format == "tar.zst":
        return _extract_tar_zst_safely(archive_path, extract_root)
    raise AssetPackError(f"Unsupported archive format: {archive_format!r}")


def download_pack(url: str, dest_path: pathlib.Path) -> None:
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    req = urllib.request.Request(url, headers={"User-Agent": "AethervaleAssetFetcher/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp, dest_path.open("wb") as out:
        shutil.copyfileobj(resp, out)


def fetch_and_install_pack(
    pack: dict[str, Any],
    repo_root: pathlib.Path,
    cache_dir: pathlib.Path,
    force: bool = False,
) -> str:
    pack_id = pack["id"]
    if not force:
        ok, msg = verify_installed_pack(pack, repo_root)
        if ok:
            return f"SKIP: {msg}"

    extract_root = resolve_extract_root(pack["extract_to"], repo_root)
    cache_dir.mkdir(parents=True, exist_ok=True)

    fd, tmp_name = tempfile.mkstemp(prefix=f"{pack_id}_", suffix=".download", dir=str(cache_dir))
    os.close(fd)
    tmp_path = pathlib.Path(tmp_name)

    try:
        download_pack(pack["url"], tmp_path)
        actual_sha, actual_bytes = sha256_file(tmp_path)

        expected_bytes = pack["bytes"]
        if expected_bytes > 0 and actual_bytes != expected_bytes:
            raise AssetPackError(
                f"Pack {pack_id!r} byte size mismatch: expected {expected_bytes}, got {actual_bytes}"
            )
        if actual_sha != pack["sha256"]:
            raise AssetPackError(
                f"Pack {pack_id!r} SHA-256 mismatch: expected {pack['sha256']}, got {actual_sha}"
            )

        archive_format = detect_archive_format(pack, tmp_path)
        extracted_files = extract_archive_safely(tmp_path, archive_format, extract_root)
        if not extracted_files:
            raise AssetPackError(f"Pack {pack_id!r} archive contained no regular files")

        receipt = {
            "schema_version": 1,
            "id": pack_id,
            "version": pack["version"],
            "sha256": actual_sha,
            "bytes": actual_bytes,
            "license": pack["license"],
            "files": extracted_files,
        }
        receipt_file = receipt_path_for(extract_root, pack_id)
        receipt_file.write_text(json.dumps(receipt, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        return f"OK: Installed {pack_id!r} v{pack['version']} ({len(extracted_files)} file(s), {actual_bytes} bytes)"
    finally:
        if tmp_path.exists():
            tmp_path.unlink()


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Fetch and verify Aethervale external asset packs (ADR-0012 Phase 11C)."
    )
    parser.add_argument(
        "--manifest",
        type=pathlib.Path,
        default=None,
        help="Path to asset_manifest.json (default: <repo-root>/client-ue/Content/asset_manifest.json)",
    )
    parser.add_argument(
        "--repo-root",
        type=pathlib.Path,
        default=DEFAULT_REPO_ROOT,
        help="Repository root directory (default: auto-detected)",
    )
    parser.add_argument(
        "--cache-dir",
        type=pathlib.Path,
        default=None,
        help="Temporary download cache directory (default: <repo-root>/client-ue/RawAssets/packs)",
    )
    parser.add_argument(
        "--pack",
        action="append",
        dest="packs",
        default=None,
        help="Restrict operation to specific pack id(s) (repeatable)",
    )
    parser.add_argument(
        "--verify",
        action="store_true",
        help="Verify installed packs against manifest without downloading; exit non-zero on failure",
    )
    parser.add_argument(
        "--ci-skip",
        action="store_true",
        help="Exit 0 immediately without network access (CI fallback mode)",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Re-download and re-extract even if pack is already verified",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.ci_skip:
        print("CI-SKIP: Skipping external asset-pack fetch (fallback mode active).")
        return 0

    repo_root = args.repo_root.resolve()
    manifest_path = (args.manifest or (repo_root / "client-ue" / "Content" / "asset_manifest.json")).resolve()
    cache_dir = (args.cache_dir or (repo_root / "client-ue" / "RawAssets" / "packs")).resolve()

    try:
        manifest = load_and_validate_manifest(manifest_path, repo_root)
    except AssetPackError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    packs: list[dict[str, Any]] = manifest["packs"]
    if args.packs:
        requested = set(args.packs)
        packs = [p for p in packs if p["id"] in requested]
        found = {p["id"] for p in packs}
        missing = requested - found
        if missing:
            print(f"ERROR: Unknown pack id(s): {sorted(missing)}", file=sys.stderr)
            return 1

    # Packs recorded with bytes == 0 were never published (placeholder entries whose
    # release download returns 404). Skip them so one fetch still installs the real packs.
    published: list[dict[str, Any]] = []
    for pack in packs:
        if pack.get("bytes", 0) == 0:
            print(f"SKIP: Pack {pack['id']!r} is an unpublished placeholder (bytes: 0)")
        else:
            published.append(pack)
    packs = published

    if args.verify:
        failures = 0
        for pack in packs:
            ok, msg = verify_installed_pack(pack, repo_root)
            if ok:
                print(f"OK: {msg}")
            else:
                print(f"FAIL: {msg}", file=sys.stderr)
                failures += 1
        return 0 if failures == 0 else 1

    for pack in packs:
        try:
            msg = fetch_and_install_pack(pack, repo_root, cache_dir, force=args.force)
            print(msg)
        except Exception as exc:
            print(f"ERROR: Failed to fetch pack {pack['id']!r}: {exc}", file=sys.stderr)
            return 1

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
