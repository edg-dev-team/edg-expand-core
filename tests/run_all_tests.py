#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Unified pure-C++20 unit test runner for EDG Expand Core (edg-expand-core).
Compiles and executes every module's standalone unit test suite under MSVC /W4.
"""
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TESTS_DIR = ROOT / "tests"
OUT_DIR = TESTS_DIR / "out"

SUITES = [
    ("edg_mod_patcher", TESTS_DIR / "edg_mod_patcher" / "test_patch_engine.cpp", ROOT / "src" / "modules" / "edg_mod_patcher"),
    ("edg_script_ext", TESTS_DIR / "edg_script_ext" / "test_value_expr.cpp", ROOT / "src" / "modules" / "edg_script_ext"),
    ("edg_script_ext_formula", TESTS_DIR / "edg_script_ext" / "test_formula_expr.cpp", ROOT / "src" / "modules" / "edg_script_ext"),
    ("edg_script_ext_primitives", TESTS_DIR / "edg_script_ext" / "test_primitive_logic.cpp", ROOT / "src" / "modules" / "edg_script_ext"),
    ("edg_power_rules", TESTS_DIR / "edg_power_rules" / "test_power_rule_math.cpp", ROOT / "src" / "modules" / "edg_power_rules"),
    ("edg_map_modes", TESTS_DIR / "edg_map_modes" / "test_edg_map_modes.cpp", ROOT / "src" / "modules" / "edg_map_modes"),
    ("edg_building_actions", TESTS_DIR / "edg_building_actions" / "test_building_filter.cpp", ROOT / "src" / "modules" / "edg_building_actions"),
    ("edg_vanilla_fixes", TESTS_DIR / "edg_vanilla_fixes" / "test_vanilla_fixes.cpp", ROOT / "src" / "modules" / "edg_vanilla_fixes"),
    ("edg_dynamic_flags", TESTS_DIR / "edg_dynamic_flags" / "test_edg_dynamic_flags.cpp", ROOT / "src" / "modules" / "edg_dynamic_flags"),
    ("edg_macro_actions", TESTS_DIR / "edg_macro_actions" / "test_edg_macro_actions.cpp", ROOT / "src" / "modules" / "edg_macro_actions"),
]


def find_vcvars():
    vswhere = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    p = subprocess.run([vswhere, "-latest", "-products", "*", "-property", "installationPath"],
                       capture_output=True, timeout=30)
    root = p.stdout.decode("gbk", "replace").strip().splitlines()[0]
    return os.path.join(root, r"VC\Auxiliary\Build\vcvars64.bat")


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    vcvars = find_vcvars()
    comspec = os.environ.get("ComSpec", r"C:\Windows\System32\cmd.exe")
    failures = 0

    for name, src_cpp, inc_dir in SUITES:
        exe_path = OUT_DIR / f"test_{name}.exe"
        obj_path = OUT_DIR / f"test_{name}.obj"
        cmd = (
            f'call "{vcvars}" >nul && '
            f'cl /nologo /std:c++20 /W4 /utf-8 /EHsc /I"{inc_dir}" /I"{ROOT / "src"}" '
            f'/Fo:"{obj_path}" /Fe:"{exe_path}" "{src_cpp}" && '
            f'"{exe_path}"'
        )
        print(f"=== Running test suite: {name} ===")
        p = subprocess.run(f'"{comspec}" /d /s /c "{cmd}"', cwd=str(OUT_DIR), capture_output=True, timeout=120)
        out = p.stdout.decode("utf-8", "replace") + p.stderr.decode("utf-8", "replace")
        sys.stdout.buffer.write(out.encode("utf-8", "replace"))
        if p.returncode != 0:
            print(f"[FAIL] {name} exited with {p.returncode}\n")
            failures += 1
        else:
            print(f"[PASS] {name}\n")

    if failures:
        print(f"SUMMARY: {failures} suite(s) FAILED")
        return 1
    print(f"SUMMARY: All {len(SUITES)} test suites PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
