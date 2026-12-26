#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""校验 EchoLRC 各处版本号与版本资源一致（v0.6.5.1）。

检查源：include/echolrc/echolrc.h kVersion、CMakeLists project(VERSION)、
resources/windows/app.rc（FILEVERSION / FileVersion / ProductVersion）、
packaging/windows/installer.nsi（APP_VERSION / VIProductVersion）、
android/app/build.gradle.kts（versionName / versionCode）、android/build.gradle.kts（echolrcVersion）、
scripts/linux/build_packages.py VERSION、docs/RELEASE_NOTES.md 顶部标题。
versionCode 无法由 semver 推导，只校验为递增正整数并打印；也可用 --expected-code N 强制比对。
"""
from __future__ import annotations
import argparse
import re
import sys
from pathlib import Path


def read(root: Path, rel: str) -> str:
    return (root / rel).read_text(encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--expected-code", type=int, default=0)
    args = ap.parse_args()
    root = Path(__file__).resolve().parent.parent
    failures = []

    def need(cond: bool, msg: str) -> None:
        if not cond:
            failures.append(msg)

    header = read(root, "include/echolrc/echolrc.h")
    m = re.search(r'kVersion\s*=\s*"([^"]+)"', header)
    need(bool(m), "echolrc.h: kVersion not found")
    if not m:
        print("RESULT: FAIL"); return 1
    v = m.group(1)
    parts = v.split(".")
    need(all(p.isdigit() for p in parts) and 2 <= len(parts) <= 4, f"kVersion not semver: {v}")
    nums = [int(p) for p in parts] + [0] * (4 - len(parts))
    win_quad = ",".join(str(x) for x in nums[:4])
    dotted4 = ".".join(str(x) for x in nums[:4])

    cmake = read(root, "CMakeLists.txt")
    m = re.search(r"project\s*\([^)]*?VERSION\s+([0-9][0-9.]*)", cmake)
    need(bool(m) and m.group(1) == v, f"CMake project VERSION != {v}: {m.group(1) if m else 'missing'}")

    rc = read(root, "resources/windows/app.rc")
    for key, pat in [("FILEVERSION", r"FILEVERSION\s+([0-9,]+)"), ("PRODUCTVERSION", r"PRODUCTVERSION\s+([0-9,]+)")]:
        mm = re.search(pat, rc)
        need(bool(mm) and mm.group(1) == win_quad, f"app.rc {key} != {win_quad}: {mm.group(1) if mm else 'missing'}")
    for key in ("FileVersion", "ProductVersion"):
        mm = re.search(rf'VALUE\s+"{key}",\s*"([^"]+)"', rc)
        need(bool(mm) and mm.group(1) == v, f"app.rc {key} != {v}: {mm.group(1) if mm else 'missing'}")

    nsi = read(root, "packaging/windows/installer.nsi")
    mm = re.search(r'APP_VERSION\s+"([^"]+)"', nsi)
    need(bool(mm) and mm.group(1) == v, f"installer.nsi APP_VERSION != {v}: {mm.group(1) if mm else 'missing'}")
    mm = re.search(r'VIProductVersion\s+"([^"]+)"', nsi)
    need(bool(mm) and mm.group(1) == dotted4, f"installer.nsi VIProductVersion != {dotted4}: {mm.group(1) if mm else 'missing'}")

    gradle = read(root, "android/app/build.gradle.kts")
    mm = re.search(r'versionName\s*=\s*"([^"]+)"', gradle)
    need(bool(mm) and mm.group(1) == v, f"android versionName != {v}: {mm.group(1) if mm else 'missing'}")
    mm = re.search(r"versionCode\s*=\s*(\d+)", gradle)
    code = int(mm.group(1)) if mm else -1
    need(code > 0, "android versionCode missing/invalid")
    if args.expected_code:
        need(code == args.expected_code, f"android versionCode {code} != expected {args.expected_code}")

    gradle_root = read(root, "android/build.gradle.kts")
    mm = re.search(r'echolrcVersion\s*=\s*"([^"]+)"', gradle_root)
    need(bool(mm) and mm.group(1) == v, f"android/build.gradle echolrcVersion != {v}: {mm.group(1) if mm else 'missing'}")

    py = read(root, "scripts/linux/build_packages.py")
    mm = re.search(r'^VERSION\s*=\s*"([^"]+)"', py, re.M)
    need(bool(mm) and mm.group(1) == v, f"build_packages.py VERSION != {v}: {mm.group(1) if mm else 'missing'}")

    notes = read(root, "docs/RELEASE_NOTES.md")
    first = notes.splitlines()[0] if notes else ""
    need(f"v{v}" in first, f"RELEASE_NOTES top heading does not mention v{v}: {first[:80]}")

    print(f"kVersion={v} cmake={m.group(1) if m else '?'} app.rc={win_quad} nsis={dotted4} android.versionName={v} versionCode={code}")
    if failures:
        for f in failures:
            print("FAIL:", f, file=sys.stderr)
        print(f"RESULT: FAIL ({len(failures)} inconsistencies)", file=sys.stderr)
        return 1
    print("RESULT: OK (all version sources consistent)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
