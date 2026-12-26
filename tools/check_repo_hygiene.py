#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Repository hygiene, copyright safety, and manifest/i18n validator for edg-expand-core.

Zero external dependencies (Python 3.11+ standard library only).
Runs both locally and in CI without requiring an Anvil SDK download or eu4.exe.
"""
from __future__ import annotations

import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile
import tomllib

if hasattr(sys.stdout, "reconfigure"):
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass

ROOT = pathlib.Path(__file__).resolve().parent.parent

FORBIDDEN_BINARY_EXTS = {".dll", ".exe", ".pdb", ".lib", ".obj", ".o", ".zip"}
PERSONAL_PATH_RE = re.compile(
    r"(file:///|[A-Za-z]:[\\/]+Users[\\/]+(?!<)|[A-Za-z]:[\\/]+(?:tools|game|steam)[\\/]|WorkSpace_Zcode|anvil-sdk-v1\.29-local)",
    re.I,
)
RAW_BYTES_LINE_RE = re.compile(r"^\s*bytes\s*=")


def load_toml(path: pathlib.Path) -> dict:
    with path.open("rb") as f:
        return tomllib.load(f)


def check_symbols(errors: list[str]) -> None:
    sym_path = ROOT / "symbols.toml"
    lock_path = ROOT / "symbols.lock"
    if not sym_path.is_file():
        errors.append("Missing symbols.toml")
        return
    if not lock_path.is_file():
        errors.append("Missing symbols.lock")

    text = sym_path.read_text(encoding="utf-8")
    for idx, line in enumerate(text.splitlines(), 1):
        if RAW_BYTES_LINE_RE.match(line):
            errors.append(
                f"symbols.toml:{idx}: raw `bytes =` entry found; run Anvil SDK tools/symbols-to-digest.py before committing"
            )
    try:
        data = tomllib.loads(text)
    except Exception as exc:
        errors.append(f"symbols.toml: TOML parse error: {exc}")
        return

    symbols = data.get("symbol", {})
    if not isinstance(symbols, dict) or not symbols:
        errors.append("symbols.toml: no [symbol.*] entries found")
    else:
        print(f"[OK] symbols.toml: {len(symbols)} symbols, 0 raw bytes= entries")

    if lock_path.is_file():
        try:
            lock_data = load_toml(lock_path)
            expected_sha = str(lock_data.get("symbols_sha256", "")).strip().upper()
            lf_bytes = sym_path.read_bytes().replace(b"\r\n", b"\n")
            actual_sha = hashlib.sha256(lf_bytes).hexdigest().upper()
            if not expected_sha:
                errors.append("symbols.lock: missing symbols_sha256 field")
            elif expected_sha != actual_sha:
                errors.append(
                    f"symbols.lock: symbols_sha256 mismatch (lock={expected_sha}, actual={actual_sha}); "
                    "re-run edg_expand_core-check with -DEU4_EXE=... to refresh symbols.lock"
                )
            else:
                print(f"[OK] symbols.lock: matches symbols.toml SHA-256 ({actual_sha[:12]}...)")
        except Exception as exc:
            errors.append(f"symbols.lock: parse error: {exc}")


def check_license_and_release_files(errors: list[str]) -> None:
    for req_file in ("LICENSE", "THIRD_PARTY_NOTICES.md", ".gitattributes"):
        p = ROOT / req_file
        if not p.is_file() or p.stat().st_size == 0:
            errors.append(f"Missing or empty required release file: {req_file}")
    if not any("required release file" in e for e in errors):
        print("[OK] release & licensing files: LICENSE, THIRD_PARTY_NOTICES.md, .gitattributes present")


def check_manifests_and_translations(errors: list[str]) -> None:
    plugin_path = ROOT / "plugin.toml"
    settings_path = ROOT / "settings.toml"
    zh_path = ROOT / "translations" / "zh-Hans.toml"

    try:
        plugin = load_toml(plugin_path)
    except Exception as exc:
        errors.append(f"plugin.toml: parse error: {exc}")
        return

    if plugin.get("id") != "edg-expand-core":
        errors.append(f"plugin.toml: expected id = 'edg-expand-core', got {plugin.get('id')!r}")
    for req in ("name", "version", "authors", "description", "repository", "issues"):
        if not plugin.get(req):
            errors.append(f"plugin.toml: missing required metadata field '{req}'")

    try:
        settings = load_toml(settings_path)
    except Exception as exc:
        errors.append(f"settings.toml: parse error: {exc}")
        return

    try:
        zh = load_toml(zh_path)
    except Exception as exc:
        errors.append(f"translations/zh-Hans.toml: parse error: {exc}")
        return

    if zh.get("status") != "checked":
        errors.append(f"translations/zh-Hans.toml: status must be 'checked', got {zh.get('status')!r}")

    zh_text = zh.get("text", {})
    if not isinstance(zh_text, dict):
        errors.append("translations/zh-Hans.toml: missing [text] table")
        return

    expected_strings: set[str] = set()
    if isinstance(plugin.get("description"), str):
        expected_strings.add(plugin["description"])

    module_ids: set[str] = set()
    for mod in plugin.get("modules", []):
        if not isinstance(mod, dict):
            continue
        if mod.get("id"):
            module_ids.add(mod["id"])
        for field in ("name", "description", "group"):
            val = mod.get(field)
            if isinstance(val, str) and val:
                expected_strings.add(val)

    for key, cfg in settings.get("setting", {}).items():
        if not isinstance(cfg, dict):
            continue
        mod_ref = cfg.get("module")
        if mod_ref and mod_ref not in module_ids:
            errors.append(f"settings.toml: setting.{key} references unknown module '{mod_ref}'")
        for field in ("label", "description"):
            val = cfg.get(field)
            if isinstance(val, str) and val:
                expected_strings.add(val)

    missing_tr = sorted(s for s in expected_strings if s not in zh_text or not str(zh_text[s]).strip())
    stale_tr = sorted(s for s in zh_text if s not in expected_strings)
    for s in missing_tr:
        errors.append(f"translations/zh-Hans.toml: missing translation for {s!r}")
    for s in stale_tr:
        errors.append(f"translations/zh-Hans.toml: stale translation key {s!r}")

    if not missing_tr and not stale_tr:
        print(
            f"[OK] manifests & translations: {len(module_ids)} modules, "
            f"{len(settings.get('setting', {}))} settings, {len(zh_text)} checked zh-Hans entries"
        )


def check_i18n(errors: list[str]) -> None:
    gen_script = ROOT / "tools" / "gen_i18n_header.py"
    with tempfile.TemporaryDirectory() as tmpdir:
        out_hdr = pathlib.Path(tmpdir) / "ui_i18n.gen.hpp"
        proc = subprocess.run(
            [sys.executable, str(gen_script), "--i18n-dir", str(ROOT / "i18n"), "--out", str(out_hdr)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        if proc.returncode != 0:
            errors.append(f"i18n validation failed:\n{proc.stdout}{proc.stderr}")
        else:
            print("[OK] i18n/en.toml <-> i18n/zh-Hans.toml parity verified")


def check_tracked_files(errors: list[str]) -> None:
    proc = subprocess.run(
        ["git", "ls-files"],
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if proc.returncode != 0:
        print("[SKIP] git ls-files check (not a git checkout)")
        return

    tracked = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
    bin_hits: list[str] = []
    leak_hits: list[str] = []
    for rel in tracked:
        p = ROOT / rel
        if p.suffix.lower() in FORBIDDEN_BINARY_EXTS:
            bin_hits.append(rel)
            continue
        if rel.startswith("third_party/") or rel == "tools/check_repo_hygiene.py":
            continue
        if p.is_file() and p.suffix.lower() in {".md", ".toml", ".txt", ".cmake", ".yml", ".yaml", ".json"}:
            txt = p.read_text(encoding="utf-8", errors="ignore")
            for idx, line in enumerate(txt.splitlines(), 1):
                if PERSONAL_PATH_RE.search(line):
                    leak_hits.append(f"{rel}:{idx}: {line.strip()[:120]}")

    for b in bin_hits:
        errors.append(f"Forbidden binary tracked in git: {b}")
    for l in leak_hits:
        errors.append(f"Personal/local absolute path leaked: {l}")
    if not bin_hits and not leak_hits:
        print(f"[OK] git hygiene: {len(tracked)} tracked files, 0 binaries, 0 local path leaks")


def main() -> int:
    errors: list[str] = []
    check_symbols(errors)
    check_manifests_and_translations(errors)
    check_i18n(errors)
    check_license_and_release_files(errors)
    check_tracked_files(errors)

    if errors:
        print("\n=== HYGIENE CHECK FAILED ===")
        for err in errors:
            print(f"  [ERROR] {err}")
        return 1
    print("\n=== ALL REPOSITORY HYGIENE CHECKS PASSED ===")
    return 0


if __name__ == "__main__":
    sys.exit(main())
