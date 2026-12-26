#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""校验 EchoLRC 内置模型 Manifest 与仓库/本地打包资源的一致性（v0.6.4 P0-3）。

用法（仓库根目录）:
    python scripts/check_builtin_manifest.py                     # 有文件则校验大小/SHA；tracked=false 且缺失仅提示
    python scripts/check_builtin_manifest.py --require-all       # 发布前：全部内置模型文件必须存在并通过校验

说明：Qwen Q8/Q4 与 Silero 等大模型不入 git（.gitignore），干净 checkout 里只有 tiny；
本地/发布构建准备了这些文件后，本脚本会校验字节数与 SHA-256，避免 ModelStore/assets 与清单不一致。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
import zipfile
from pathlib import Path


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(8 * 1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", default="model-manifest/builtin-model.json")
    ap.add_argument("--require-all", action="store_true", help="所有条目文件必须存在且大小/SHA 匹配")
    ap.add_argument("--no-hash", action="store_true", help="只检查存在与字节数（大文件调试用）")
    ap.add_argument("--apk", default="", help="可选：校验最终 APK 内 assets/ 中的 Android 内置模型字节数与 SHA-256")
    ap.add_argument("--portable-dir", default="", help="可选：校验 Windows 便携包目录 <dir>/models/<fileName> 内全部 Windows 内置模型字节数与 SHA-256")
    args = ap.parse_args()
    root = Path(__file__).resolve().parent.parent
    manifest_path = (root / args.manifest).resolve()
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    if data.get("schemaVersion") != 1 or not isinstance(data.get("models"), list):
        print("FAIL: unsupported manifest schema", file=sys.stderr)
        return 1
    failures = 0
    seen = set()
    for item in data["models"]:
        mid = item.get("id", "<missing id>")
        if mid in seen:
            print(f"FAIL: duplicate id {mid}", file=sys.stderr)
            failures += 1
            continue
        seen.add(mid)
        for key in ("platform", "role", "fileName", "sourcePath", "sizeBytes", "sha256"):
            if key not in item:
                print(f"FAIL: {mid}: missing {key}", file=sys.stderr)
                failures += 1
        src = (root / item["sourcePath"]).resolve()
        try:
            src.relative_to(root)
        except ValueError:
            print(f"FAIL: {mid}: sourcePath escapes repository: {item['sourcePath']}", file=sys.stderr)
            failures += 1
            continue
        if not src.is_file():
            if item.get("tracked") or args.require_all:
                print(f"FAIL: {mid}: missing {item['sourcePath']}", file=sys.stderr)
                failures += 1
            else:
                print(f"SKIP: {mid}: local large model not present ({item['sourcePath']})")
            continue
        actual_size = src.stat().st_size
        if actual_size != int(item["sizeBytes"]):
            print(f"FAIL: {mid}: size {actual_size} != manifest {item['sizeBytes']}", file=sys.stderr)
            failures += 1
            continue
        if not args.no_hash:
            actual_hash = sha256_file(src)
            if actual_hash.lower() != item["sha256"].lower():
                print(f"FAIL: {mid}: sha256 {actual_hash} != manifest {item['sha256']}", file=sys.stderr)
                failures += 1
                continue
        print(f"OK: {mid}: {item['sourcePath']} ({actual_size} bytes, sha256 ok)")
    if args.apk:
        apk_path = Path(args.apk)
        if not apk_path.is_file():
            print(f"FAIL: APK not found: {args.apk}", file=sys.stderr); failures += 1
        else:
            try:
                with zipfile.ZipFile(apk_path) as zf:
                    names = set(zf.namelist())
                    for item in data["models"]:
                        if item.get("platform") != "android" or not item.get("assetPath"):
                            continue
                        apk_name = "assets/" + item["assetPath"].lstrip("/")
                        if apk_name not in names:
                            print(f"FAIL: APK missing {apk_name}", file=sys.stderr); failures += 1; continue
                        h = hashlib.sha256(); size = 0
                        with zf.open(apk_name) as f:
                            for block in iter(lambda: f.read(8 * 1024 * 1024), b""):
                                h.update(block); size += len(block)
                        if size != int(item["sizeBytes"]) or h.hexdigest().lower() != item["sha256"].lower():
                            print(f"FAIL: APK {apk_name}: size={size} sha256={h.hexdigest()} does not match manifest", file=sys.stderr); failures += 1
                        else:
                            print(f"OK: APK {apk_name} ({size} bytes, sha256 ok)")
            except zipfile.BadZipFile:
                print(f"FAIL: not a zip/APK: {args.apk}", file=sys.stderr); failures += 1
    if args.portable_dir:
        pd = Path(args.portable_dir)
        if not pd.is_dir():
            print(f"FAIL: portable dir not found: {args.portable_dir}", file=sys.stderr); failures += 1
        else:
            for item in data["models"]:
                if item.get("platform") != "windows":
                    continue
                f = pd / "models" / item["fileName"]
                if not f.is_file():
                    print(f"FAIL: portable missing {f}", file=sys.stderr); failures += 1; continue
                actual_size = f.stat().st_size
                actual_hash = sha256_file(f)
                if actual_size != int(item["sizeBytes"]) or actual_hash.lower() != item["sha256"].lower():
                    print(f"FAIL: portable {f}: size={actual_size} sha256={actual_hash} does not match manifest", file=sys.stderr); failures += 1
                else:
                    print(f"OK: portable {f.name} ({actual_size} bytes, sha256 ok)")
    if failures:
        print(f"RESULT: FAIL ({failures} problem(s))", file=sys.stderr)
        return 1
    print(f"RESULT: OK ({len(data['models'])} manifest entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
