#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""v0.6.5.2：从固定、可追溯的 GitHub Release 归档恢复不入 Git 的大模型，并逐文件按 Manifest 校验。

设计：
- `model-manifest/builtin-model.json` 的 `releaseSources` 固定官方归档（repo/tag/asset/归档 SHA-256）；
- Android 内置模型从固定 Release APK 的 `assets/models/...` 提取；
- Windows 内置模型从固定 Release NSIS 安装器的安装文件树中用完整 7z 提取（CI 安装 p7zip-full）；
- 每个恢复出的模型在落盘前校验 manifest 的 sizeBytes + sha256，失败不覆盖目标；
- 已有且校验通过的文件跳过；普通 main/PR CI 不调用本脚本（只有 tag 发布候选调用）。

用法：
  python3 scripts/prepare_release_models.py --platform all
  python3 scripts/prepare_release_models.py --platform android --cache-dir dist/android
  python3 scripts/prepare_release_models.py --root <临时根> --platform android --cache-dir <含 APK 的目录>
"""
from __future__ import annotations
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path

BLOCK = 8 * 1024 * 1024


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for b in iter(lambda: f.read(BLOCK), b""):
            h.update(b)
    return h.hexdigest()


def valid_file(path: Path, item: dict) -> bool:
    try:
        return path.is_file() and path.stat().st_size == int(item["sizeBytes"]) and sha256_file(path).lower() == item["sha256"].lower()
    except OSError:
        return False


def download(url: str, dest: Path, expected_size: int, expected_sha: str) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_name(dest.name + ".download")
    print(f"[fetch] GET {url}", flush=True)
    t0 = time.time(); done = 0; last_print = -1
    req = urllib.request.Request(url, headers={"User-Agent": "EchoLRC-release-model-restore/1"})
    try:
        with urllib.request.urlopen(req, timeout=120) as resp, tmp.open("wb") as out:
            total = int(resp.headers.get("Content-Length") or expected_size or 0)
            if expected_size and total and total != expected_size:
                raise RuntimeError(f"Content-Length {total} != pinned archive size {expected_size}")
            while True:
                b = resp.read(BLOCK)
                if not b:
                    break
                out.write(b); done += len(b)
                pct = int(done * 100 / total) if total else 0
                if pct // 5 != last_print:
                    last_print = pct // 5
                    print(f"[fetch] {dest.name}: {pct}% ({done}/{total or '?'} bytes, {time.time()-t0:.0f}s)", flush=True)
            out.flush(); os.fsync(out.fileno())
        actual_size = tmp.stat().st_size
        if expected_size and actual_size != expected_size:
            raise RuntimeError(f"downloaded size {actual_size} != pinned {expected_size}")
        actual_sha = sha256_file(tmp)
        if actual_sha.lower() != expected_sha.lower():
            raise RuntimeError(f"downloaded archive sha256 {actual_sha} != pinned {expected_sha}")
        os.replace(tmp, dest)
        print(f"[fetch] verified archive {dest.name}: {actual_size} bytes sha256 {actual_sha}", flush=True)
    except Exception:
        try:
            tmp.unlink()
        except OSError:
            pass
        raise


def restore_android(archive: Path, root: Path, needed: list[dict]) -> None:
    with zipfile.ZipFile(archive) as zf:
        names = set(zf.namelist())
        for item in needed:
            apath = "assets/" + str(item.get("assetPath", "")).lstrip("/")
            if apath not in names:
                raise RuntimeError(f"{archive.name}: missing {apath} for {item['id']}")
            dest = (root / item["sourcePath"]).resolve()
            try:
                dest.relative_to(root)
            except ValueError:
                raise RuntimeError(f"sourcePath escapes root: {item['sourcePath']}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            tmp = dest.with_name(dest.name + ".restore")
            h = hashlib.sha256(); size = 0
            try:
                with zf.open(apath) as src, tmp.open("wb") as out:
                    for b in iter(lambda: src.read(BLOCK), b""):
                        out.write(b); h.update(b); size += len(b)
                    out.flush(); os.fsync(out.fileno())
                if size != int(item["sizeBytes"]) or h.hexdigest().lower() != item["sha256"].lower():
                    raise RuntimeError(f"{item['id']}: extracted size/sha mismatch ({size} bytes, {h.hexdigest()})")
                os.replace(tmp, dest)
            finally:
                try:
                    tmp.unlink()
                except OSError:
                    pass
            print(f"[restore] {item['id']}: {item['sourcePath']} <- {archive.name}:{apath} ({size} bytes, sha256 ok)", flush=True)


def find_7z() -> str | None:
    """完整 7z（支持 NSIS）定位：PATH 优先级最高，其次 GitHub Windows runner 常见安装位置。"""
    for name in ("7z", "7z.exe", "7za", "7za.exe"):
        found = shutil.which(name)
        if found:
            return found
    candidates = [
        Path(r"C:\Program Files\7-Zip\7z.exe"),
        Path(r"C:\Program Files (x86)\7-Zip\7z.exe"),
        Path(r"C:\ProgramData\chocolatey\bin\7z.exe"),
        Path(r"C:\tools\7zip\7z.exe"),
    ]
    for c in candidates:
        if c.is_file():
            return str(c)
    return None


def restore_windows(archive: Path, root: Path, needed: list[dict]) -> None:
    seven = find_7z()
    if not seven:
        raise RuntimeError("完整 7z not found; install p7zip-full (Linux CI) or 7-Zip (Windows runner) to extract the pinned NSIS setup")
    with tempfile.TemporaryDirectory(prefix="echolrc-winmodels-", dir=str(archive.parent)) as td:
        print(f"[7z] listing/extracting {archive.name} -> {td} (can take a few minutes)", flush=True)
        r = subprocess.run([seven, "x", "-y", "-bd", f"-o{td}", str(archive)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", timeout=1800)
        if r.returncode != 0:
            raise RuntimeError(f"7z exit {r.returncode}: {r.stdout[-2000:]}")
        extracted = list(Path(td).rglob("*"))
        for item in needed:
            candidates = [p for p in extracted if p.is_file() and p.name == item["fileName"]]
            chosen = None
            for c in candidates:
                if valid_file(c, item):
                    chosen = c; break
            if chosen is None:
                raise RuntimeError(f"{archive.name}: cannot find/extract {item['fileName']} with pinned size+SHA (candidates={[str(c) for c in candidates[:5]]})")
            dest = (root / item["sourcePath"]).resolve()
            try:
                dest.relative_to(root)
            except ValueError:
                raise RuntimeError(f"sourcePath escapes root: {item['sourcePath']}")
            dest.parent.mkdir(parents=True, exist_ok=True)
            tmp = dest.with_name(dest.name + ".restore")
            try:
                shutil.copyfile(chosen, tmp)
                if not valid_file(tmp, item):
                    raise RuntimeError(f"{item['id']}: copied windows model failed sha verification")
                os.replace(tmp, dest)
            finally:
                try:
                    tmp.unlink()
                except OSError:
                    pass
            print(f"[restore] {item['id']}: {item['sourcePath']} <- {archive.name} (extracted {chosen.relative_to(Path(td))}, sha256 ok)", flush=True)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--platform", choices=["all", "android", "windows"], default="all")
    ap.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    ap.add_argument("--manifest", default="model-manifest/builtin-model.json")
    ap.add_argument("--cache-dir", default=os.environ.get("ECHOLRC_MODEL_CACHE") or str(Path(tempfile.gettempdir()) / "echolrc-release-models"))
    args = ap.parse_args()
    root = Path(args.root).resolve()
    cache = Path(args.cache_dir).resolve()
    data = json.loads((root / args.manifest).read_text(encoding="utf-8"))
    models = data.get("models") or []
    sources = data.get("releaseSources") or {}
    platforms = ["android", "windows"] if args.platform == "all" else [args.platform]
    any_needed = False
    for platform in platforms:
        selected = [m for m in models if m.get("platform") == platform]
        needed = [m for m in selected if not valid_file(root / m["sourcePath"], m)]
        if not needed:
            print(f"[skip] {platform}: all {len(selected)} manifest entries already present and verified", flush=True)
            continue
        any_needed = True
        print(f"[need] {platform}: {[m['id'] for m in needed]}", flush=True)
        src = sources.get(platform)
        if not isinstance(src, dict):
            print(f"FAIL: manifest has no releaseSources.{platform}; cannot restore {platform} models", file=sys.stderr); return 1
        for key in ("repository", "tag", "asset", "sha256", "sizeBytes"):
            if not src.get(key):
                print(f"FAIL: releaseSources.{platform} missing {key}", file=sys.stderr); return 1
        url = f"https://github.com/{src['repository']}/releases/download/{src['tag']}/{src['asset']}"
        archive = cache / src["asset"]
        try:
            if not valid_file(archive, {"sizeBytes": src["sizeBytes"], "sha256": src["sha256"]}):
                if archive.exists():
                    print(f"[fetch] cached archive invalid, re-downloading: {archive}", flush=True)
                download(url, archive, int(src["sizeBytes"]), src["sha256"])
            else:
                print(f"[cache] pinned archive already verified: {archive}", flush=True)
            cache.mkdir(parents=True, exist_ok=True)
            if platform == "android":
                restore_android(archive, root, needed)
            else:
                restore_windows(archive, root, needed)
        except Exception as e:
            print(f"FAIL: restore {platform} from {url}: {e}", file=sys.stderr)
            return 1
        for item in needed:
            if not valid_file(root / item["sourcePath"], item):
                print(f"FAIL: post-restore verification failed for {item['id']}", file=sys.stderr); return 1
    print(f"RESULT: OK ({'restored ' if any_needed else 'no download needed; '}platforms={','.join(platforms)})", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
