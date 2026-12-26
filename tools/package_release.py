#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Whitelist-only release packager for edg-expand-core (Windows x64 Anvil plugin).

Modeled after EDG's strict whitelist packaging discipline:
- Packages ONLY runtime-required plugin files plus MIT license/notice files under
  top-level `<plugin-id>/` (e.g. `edg-expand-core/`).
- Automatically excludes build/debug artifacts (*.pdb, *.lib, *.exp, *.ilk, *.obj,
  *.stamp, symbols.lock, docs, tests, src, .github, etc.) and fails hard if any
  forbidden file appears in the assembled archive.
- Verifies that staged manifests, translations, i18n catalogs, and license files in
  `build/plugin/<id>/` match the source tree byte-for-byte so stale build outputs
  can never be shipped accidentally.
- Emits `<id>-v<version>-windows-x64.zip` (plus optional `--alias-latest` copy) and
  `SHA256SUMS.txt` into `--out-dir` (default: `<repo>/dist`).

Zero external dependencies (Python 3.11+ standard library only).
"""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys
import tomllib
import zipfile

if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

ROOT = pathlib.Path(__file__).resolve().parent.parent

# Top-level static text/license files that must exist in both repo and staging dir
# and match byte-for-byte.
SYNCED_ROOT_FILES: tuple[str, ...] = (
    "plugin.toml",
    "settings.toml",
    "symbols.toml",
    "LICENSE",
    "THIRD_PARTY_NOTICES.md",
)

# Subdirectories whose *.toml files are whitelisted and checked against the repo.
SYNCED_TOML_DIRS: tuple[str, ...] = (
    "translations",
    "i18n",
)

FORBIDDEN_EXTS: set[str] = {
    ".pdb",
    ".ilk",
    ".lib",
    ".exp",
    ".obj",
    ".o",
    ".stamp",
    ".log",
    ".tmp",
    ".bak",
    ".pyc",
    ".pyo",
}

FORBIDDEN_NAMES: set[str] = {
    "symbols.lock",
    "thumbs.db",
    ".ds_store",
    "desktop.ini",
    "agents.md",
    "contributing.md",
    "changelog.md",
    "security.md",
    "code_of_conduct.md",
    "cmakelists.txt",
    "cmakepresets.json",
}


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def format_size(num_bytes: int) -> str:
    mb = num_bytes / (1024 * 1024)
    if mb >= 1.0:
        return f"{mb:.2f} MB"
    return f"{num_bytes / 1024:.1f} KB"


def load_manifest() -> tuple[str, str, str]:
    manifest_path = ROOT / "plugin.toml"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing plugin.toml at {manifest_path}")
    with manifest_path.open("rb") as f:
        data = tomllib.load(f)
    pid = str(data["id"]).strip()
    ver = str(data["version"]).strip()
    entry = str(data["entry"]).strip()
    return pid, ver, entry


def collect_whitelist_entries(
    build_dir: pathlib.Path,
    pid: str,
    entry_dll: str,
) -> tuple[list[tuple[pathlib.Path, str]], list[str]]:
    """Build exact whitelist [(disk_path, arcname)] and report any excluded stray files."""
    if not build_dir.is_dir():
        raise FileNotFoundError(
            f"Staged plugin directory not found: {build_dir}\n"
            "Build the Release target first (see README.md)."
        )

    errors: list[str] = []
    expected_rels: list[str] = [entry_dll, *SYNCED_ROOT_FILES]

    # Validate DLL presence and PE header sanity ("MZ")
    dll_path = build_dir / entry_dll
    if not dll_path.is_file() or dll_path.stat().st_size == 0:
        errors.append(f"Missing or empty plugin DLL: {dll_path}")
    else:
        with dll_path.open("rb") as f:
            magic = f.read(2)
        if magic != b"MZ":
            errors.append(f"Plugin DLL does not start with PE 'MZ' header: {dll_path}")

    # Validate synced root files exist in build_dir and match source repo byte-for-byte
    for rel in SYNCED_ROOT_FILES:
        src_p = ROOT / rel
        dst_p = build_dir / rel
        if not src_p.is_file():
            errors.append(f"Missing required source file in repo: {src_p}")
            continue
        if not dst_p.is_file():
            errors.append(
                f"Missing required file in staged build dir: {dst_p} "
                "(re-run CMake Release build to refresh staged assets)"
            )
            continue
        if src_p.read_bytes() != dst_p.read_bytes():
            errors.append(
                f"Stale staged file detected: {rel} differs between repo and {build_dir}; "
                "re-run a fresh Release build before packaging"
            )

    # Validate translations/*.toml and i18n/*.toml
    for subdir in SYNCED_TOML_DIRS:
        repo_sub = ROOT / subdir
        build_sub = build_dir / subdir
        if not repo_sub.is_dir():
            errors.append(f"Missing source directory in repo: {repo_sub}")
            continue
        src_tomls = sorted(p for p in repo_sub.glob("*.toml") if p.is_file())
        if not src_tomls:
            errors.append(f"No *.toml files found in {repo_sub}")
            continue
        for src_p in src_tomls:
            rel = f"{subdir}/{src_p.name}"
            dst_p = build_dir / rel
            expected_rels.append(rel)
            if not dst_p.is_file():
                errors.append(f"Missing staged file: {dst_p}")
            elif src_p.read_bytes() != dst_p.read_bytes():
                errors.append(f"Stale staged file detected: {rel} differs from repo")
        if build_sub.is_dir():
            src_names = {p.name for p in src_tomls}
            for extra in sorted(build_sub.glob("*.toml")):
                if extra.name not in src_names:
                    errors.append(
                        f"Stale extra TOML in staged dir (not in repo): {subdir}/{extra.name}"
                    )

    if errors:
        raise RuntimeError("Staging validation failed:\n  - " + "\n  - ".join(errors))

    whitelist_set = set(expected_rels)
    excluded: list[str] = []
    for p in sorted(build_dir.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(build_dir).as_posix()
        if rel not in whitelist_set:
            excluded.append(rel)

    entries: list[tuple[pathlib.Path, str]] = [
        (build_dir / rel, f"{pid}/{rel}") for rel in sorted(expected_rels)
    ]
    return entries, excluded


def verify_archive(zip_path: pathlib.Path, expected_arcnames: list[str]) -> None:
    with zipfile.ZipFile(zip_path, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise RuntimeError(f"Corrupted entry in {zip_path.name}: {bad}")
        actual = sorted(zf.namelist())
        expected = sorted(expected_arcnames)
        if actual != expected:
            raise RuntimeError(
                f"Archive content mismatch in {zip_path.name}:\n"
                f"  expected={expected}\n  actual={actual}"
            )
        for name in actual:
            p = pathlib.PurePosixPath(name)
            if p.suffix.lower() in FORBIDDEN_EXTS or p.name.lower() in FORBIDDEN_NAMES:
                raise RuntimeError(f"Forbidden file found in archive {zip_path.name}: {name}")


def write_zip_atomic(
    out_zip: pathlib.Path,
    entries: list[tuple[pathlib.Path, str]],
    compress_level: int,
) -> None:
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    tmp_zip = out_zip.with_suffix(".zip.part")
    try:
        with zipfile.ZipFile(
            tmp_zip,
            "w",
            compression=zipfile.ZIP_DEFLATED,
            compresslevel=compress_level,
        ) as zf:
            for src_path, arcname in entries:
                zf.write(src_path, arcname=arcname)
        if out_zip.exists():
            out_zip.unlink()
        tmp_zip.replace(out_zip)
    except Exception:
        if tmp_zip.exists():
            tmp_zip.unlink()
        raise


def main() -> int:
    pid, ver, entry_dll = load_manifest()
    default_build_dir = ROOT / "build" / "plugin" / pid
    default_out_dir = ROOT / "dist"

    parser = argparse.ArgumentParser(
        description="Package edg-expand-core release zip using a strict runtime + license whitelist."
    )
    parser.add_argument(
        "--build-dir",
        type=pathlib.Path,
        default=default_build_dir,
        help=f"Staged plugin folder (default: {default_build_dir})",
    )
    parser.add_argument(
        "--out-dir",
        type=pathlib.Path,
        default=default_out_dir,
        help=f"Output directory for release artifacts (default: {default_out_dir})",
    )
    parser.add_argument(
        "--expect-version",
        type=str,
        default=None,
        help="Optional expected version (e.g. '1.0.0' or 'v1.0.0') to assert against plugin.toml",
    )
    parser.add_argument(
        "--alias-latest",
        action="store_true",
        help="Also emit an unversioned '<id>-windows-x64.zip' copy alongside the versioned archive",
    )
    parser.add_argument(
        "--compress-level",
        type=int,
        default=9,
        choices=range(1, 10),
        help="DEFLATE compression level 1-9 (default: 9)",
    )
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate staging and print whitelist summary without writing archives",
    )
    args = parser.parse_args()

    if args.expect_version:
        expected_ver = args.expect_version.strip().lstrip("vV")
        if expected_ver != ver:
            print(
                f"[ERROR] Version mismatch: expected {expected_ver!r}, plugin.toml has {ver!r}",
                file=sys.stderr,
            )
            return 2

    build_dir = args.build_dir.resolve()
    out_dir = args.out_dir.resolve()

    try:
        entries, excluded = collect_whitelist_entries(build_dir, pid, entry_dll)
    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 1

    zip_names = [f"{pid}-v{ver}-windows-x64.zip"]
    if args.alias_latest:
        zip_names.append(f"{pid}-windows-x64.zip")

    raw_total = sum(p.stat().st_size for p, _ in entries)
    dll_sha = sha256_file(build_dir / entry_dll)

    print("=== edg-expand-core Release Package Summary ===")
    print(f"  Plugin ID   : {pid}")
    print(f"  Version     : v{ver}")
    print(f"  Build Dir   : {build_dir}")
    print(f"  Out Dir     : {out_dir}")
    print(f"  Archives    : {', '.join(zip_names)}")
    print(f"  Whitelist   : {len(entries)} files ({format_size(raw_total)} uncompressed)")
    for src_p, arcname in entries:
        print(f"    + {arcname:48s} {format_size(src_p.stat().st_size):>10s}")
    print(f"  Excluded    : {', '.join(excluded) if excluded else '(none)'}")
    print(f"  DLL SHA-256 : {dll_sha}")

    if args.dry_run:
        print("[dry-run] Validation passed; no archives written.")
        return 0

    expected_arcnames = [arc for _, arc in entries]
    out_zips: list[pathlib.Path] = []
    for zname in zip_names:
        zpath = out_dir / zname
        write_zip_atomic(zpath, entries, args.compress_level)
        verify_archive(zpath, expected_arcnames)
        out_zips.append(zpath)
        print(f"[OK] Wrote & verified {zpath.name} ({format_size(zpath.stat().st_size)})")

    sum_lines = [f"{sha256_file(zp)}  {zp.name}" for zp in out_zips]
    sum_lines.append(f"{dll_sha}  {pid}/{entry_dll}")
    sums_path = out_dir / "SHA256SUMS.txt"
    sums_path.write_text("\n".join(sum_lines) + "\n", encoding="utf-8")
    print(f"[OK] Wrote {sums_path.name}:")
    for ln in sum_lines:
        print(f"  {ln}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
