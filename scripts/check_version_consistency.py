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
import json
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
    # v0.6.5.3：Android versionCode 不再只检查正整数——从唯一映射读取预期值并强制版本单调递增，防回退/复用。
    map_path = root / "scripts" / "version_codes.json"
    expected_from_map = None
    if not map_path.is_file():
        need(False, "scripts/version_codes.json missing (versionCode mapping required)")
    else:
        try:
            codes = json.loads(map_path.read_text(encoding="utf-8")).get("codes", {})
            def vt(s): return tuple(int(x) for x in s.split("."))
            parsed = sorted((vt(k), k, int(val)) for k, val in codes.items())
            oknums = True
            for _, k, val in parsed:
                if val <= 0: need(False, f"version_codes.json: invalid versionCode for {k}"); oknums = False
            for prev, cur in zip(parsed, parsed[1:]):
                if cur[0] == prev[0]: need(False, f"version_codes.json: duplicate semver {cur[1]}"); oknums = False
                if cur[2] <= prev[2]: need(False, f"version_codes.json: versionCode for {cur[1]} ({cur[2]}) must be > {prev[1]} ({prev[2]}) (no reuse/rollback)"); oknums = False
            if oknums and v not in codes:
                need(False, f"kVersion {v} is missing from scripts/version_codes.json; add its expected Android versionCode")
            elif v in codes:
                expected_from_map = int(codes[v])
                need(code == expected_from_map, f"android versionCode {code} != version_codes.json expected {expected_from_map} for {v}")
            if args.expected_code and expected_from_map is not None:
                need(args.expected_code == expected_from_map, f"--expected-code {args.expected_code} != mapping {expected_from_map}")
        except Exception as e:
            need(False, f"cannot parse scripts/version_codes.json: {e}")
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
