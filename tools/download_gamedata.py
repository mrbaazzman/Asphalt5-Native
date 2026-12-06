"""Download and verify Asphalt 5 HD (3.3.7) game assets directly from an APK's Gameloft CDN manifest.

Parses `GameInstaller` from the APK's `classes.dex` (`wA` CDN URL and the 345-file
`(wI, wJ)` manifest), downloads `AndroidResources_PVRT.zip` from Gameloft's server
with HTTP Range resume support, stream-decompresses the zlib container to unpack any
missing or wrong-size files atomically into `gamedata/`, verifies sizes and optional
`analysis/data-manifest.sha256`, and extracts `res/raw/*`, `classes.dex`, and
`lib/armeabi/libasphalt5.so` into `analysis/apk_extract/`.
"""

from __future__ import annotations

import argparse
import os
import posixpath
import struct
import sys
import time
import urllib.error
import urllib.request
import zipfile
import zlib
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
USER_AGENT = "Dalvik/1.4.0 (Linux; U; Android 2.2; GT-P1000 Build/FROYO)"
CHUNK_SIZE = 256 * 1024


@dataclass(frozen=True)
class PackEntry:
    name: str
    size: int


def find_apk(explicit: str | None, edition: str = "3.3.7") -> Path | None:
    if explicit:
        p = Path(explicit)
        if not p.is_absolute():
            p = (Path.cwd() / p).resolve()
        return p if p.is_file() else None
    exact_name = "Asphalt 5 3.4.1.apk" if edition == "3.4.1" else "Asphalt 5 HD 3.3.7.apk"
    tag = "3.4.1" if edition == "3.4.1" else "3.3.7"
    for base in (Path.cwd(), ROOT):
        exact = base / exact_name
        if exact.is_file():
            return exact
        apks = sorted(base.glob("*.apk"))
        if apks:
            preferred = [a for a in apks if tag in a.name.lower()]
            if not preferred:
                preferred = [a for a in apks if "asphalt" in a.name.lower()]
            return preferred[0] if preferred else apks[0]
    return None


def _dex_uleb(dex: bytes, pos: int) -> tuple[int, int]:
    res = 0
    shift = 0
    while True:
        b = dex[pos]
        pos += 1
        res |= (b & 0x7F) << shift
        if not (b & 0x80):
            return res, pos
        shift += 7


def _dex_insn_units(op: int) -> int:
    if op <= 0x11:
        if op in (0x02, 0x05, 0x08):
            return 2
        if op in (0x03, 0x06, 0x09):
            return 3
        return 1
    if op == 0x12:
        return 1
    if op in (0x13, 0x15, 0x16, 0x19, 0x1A, 0x1C, 0x1F, 0x20, 0x22, 0x23, 0x29):
        return 2
    if op in (0x14, 0x17, 0x1B, 0x24, 0x25, 0x26, 0x2A, 0x2B, 0x2C):
        return 3
    if op == 0x18:
        return 5
    if op == 0x28:
        return 1
    if 0x2D <= op <= 0x6D:
        return 2
    if 0x6E <= op <= 0x78:
        return 3
    if 0x90 <= op <= 0xAF or 0xD0 <= op <= 0xE2:
        return 2
    return 1


def parse_dex_manifest(dex: bytes) -> tuple[str, list[PackEntry]]:
    if len(dex) < 0x70 or dex[:4] != b"dex\n":
        raise RuntimeError("Invalid classes.dex header")
    (
        str_cnt, str_off,
        typ_cnt, typ_off,
        _proto_cnt, _proto_off,
        fld_cnt, fld_off,
        mth_cnt, mth_off,
        cls_cnt, cls_off,
    ) = struct.unpack_from("<12I", dex, 0x38)

    def get_str(idx: int) -> str:
        if idx >= str_cnt:
            return ""
        off, = struct.unpack_from("<I", dex, str_off + idx * 4)
        _, p = _dex_uleb(dex, off)
        e = dex.find(b"\x00", p)
        return dex[p:e].decode("utf-8", "replace")

    def get_type(idx: int) -> str:
        if idx >= typ_cnt:
            return ""
        sidx, = struct.unpack_from("<I", dex, typ_off + idx * 4)
        return get_str(sidx)

    def get_field_name(idx: int) -> str:
        if idx >= fld_cnt:
            return ""
        _, _, nidx = struct.unpack_from("<HHI", dex, fld_off + idx * 8)
        return get_str(nidx)

    def get_method_name(idx: int) -> str:
        if idx >= mth_cnt:
            return ""
        _, _, nidx = struct.unpack_from("<HHI", dex, mth_off + idx * 8)
        return get_str(nidx)

    clinit_off = init_off = 0
    for i in range(cls_cnt):
        c_idx, _, _, _, _, _, cdata_off, _ = struct.unpack_from("<8I", dex, cls_off + i * 32)
        if get_type(c_idx).endswith("GameInstaller;") and cdata_off:
            p = cdata_off
            sf_cnt, p = _dex_uleb(dex, p)
            if_cnt, p = _dex_uleb(dex, p)
            dm_cnt, p = _dex_uleb(dex, p)
            _vm_cnt, p = _dex_uleb(dex, p)
            for _ in range(sf_cnt + if_cnt):
                _, p = _dex_uleb(dex, p)
                _, p = _dex_uleb(dex, p)
            mid = 0
            for _ in range(dm_cnt):
                d, p = _dex_uleb(dex, p)
                mid += d
                _, p = _dex_uleb(dex, p)
                coff, p = _dex_uleb(dex, p)
                mn = get_method_name(mid)
                if mn == "<clinit>":
                    clinit_off = coff
                elif mn == "<init>":
                    init_off = coff
            break

    if not init_off:
        raise RuntimeError("GameInstaller.<init> not found in classes.dex")

    # Extract wA URL from <clinit> when present (3.3.7); 3.4.1 uses res/raw/datalink.txt
    url = ""
    reg_str: dict[int, str] = {}
    if clinit_off:
        ins_cnt, = struct.unpack_from("<I", dex, clinit_off + 12)
        base = clinit_off + 16
        i = 0
        while i < ins_cnt:
            w, = struct.unpack_from("<H", dex, base + i * 2)
            op = w & 0xFF
            if w == 0x0300 and i + 4 <= ins_cnt:
                ew, sz = struct.unpack_from("<HI", dex, base + (i + 1) * 2)
                i += 4 + (ew * sz + 1) // 2
                continue
            if op == 0x1A and i + 2 <= ins_cnt:
                sidx, = struct.unpack_from("<H", dex, base + (i + 1) * 2)
                reg_str[(w >> 8) & 0xFF] = get_str(sidx)
                i += 2
                continue
            if op == 0x1B and i + 3 <= ins_cnt:
                sidx, = struct.unpack_from("<I", dex, base + (i + 1) * 2)
                reg_str[(w >> 8) & 0xFF] = get_str(sidx)
                i += 3
                continue
            if op == 0x69 and i + 2 <= ins_cnt:
                fidx, = struct.unpack_from("<H", dex, base + (i + 1) * 2)
                val = reg_str.get((w >> 8) & 0xFF, "")
                if get_field_name(fidx) == "wA" and val.startswith(("http://", "https://")):
                    url = val
                    break
            i += _dex_insn_units(op)

    # Extract filenames (wI or mResourcesFiles_PVRT) and sizes from <init>
    ins2_cnt, = struct.unpack_from("<I", dex, init_off + 12)
    base2 = init_off + 16
    reg_str.clear()
    names: list[str] = []
    sizes: list[int] = []
    in_wi = False
    got_wi = False
    i = 0
    while i < ins2_cnt:
        w, = struct.unpack_from("<H", dex, base2 + i * 2)
        op = w & 0xFF
        if w == 0x0300 and i + 4 <= ins2_cnt:
            ew, sz = struct.unpack_from("<HI", dex, base2 + (i + 1) * 2)
            i += 4 + (ew * sz + 1) // 2
            continue
        if op == 0x23 and not got_wi and not names:
            in_wi = True
            i += 2
            continue
        if in_wi and op == 0x1A and i + 2 <= ins2_cnt:
            sidx, = struct.unpack_from("<H", dex, base2 + (i + 1) * 2)
            reg_str[(w >> 8) & 0xFF] = get_str(sidx)
            i += 2
            continue
        if in_wi and op == 0x1B and i + 3 <= ins2_cnt:
            sidx, = struct.unpack_from("<I", dex, base2 + (i + 1) * 2)
            reg_str[(w >> 8) & 0xFF] = get_str(sidx)
            i += 3
            continue
        if in_wi and op == 0x4D and i + 2 <= ins2_cnt:
            names.append(reg_str[(w >> 8) & 0xFF])
            i += 2
            continue
        if in_wi and op == 0x5B and i + 2 <= ins2_cnt:
            fidx, = struct.unpack_from("<H", dex, base2 + (i + 1) * 2)
            if get_field_name(fidx) in ("wI", "mResourcesFiles_PVRT"):
                in_wi = False
                got_wi = True
            i += 2
            continue
        if got_wi and op == 0x26 and i + 3 <= ins2_cnt:
            rel, = struct.unpack_from("<i", dex, base2 + (i + 1) * 2)
            poff = base2 + (i + rel) * 2
            ident, ew, sz = struct.unpack_from("<HHI", dex, poff)
            if ident == 0x0300 and ew == 4 and sz == len(names):
                sizes = list(struct.unpack_from(f"<{sz}I", dex, poff + 8))
                break
        i += _dex_insn_units(op)

    if not names or len(names) != len(sizes):
        raise RuntimeError("Failed to extract PVRT manifest from GameInstaller.<init>")

    return url, [PackEntry(n, s) for n, s in zip(names, sizes)]


def load_manifest_from_apk(apk_path: Path, url_override: str | None) -> tuple[str, list[PackEntry]]:
    with zipfile.ZipFile(apk_path, "r") as apk:
        dex = apk.read("classes.dex")
        url, entries = parse_dex_manifest(dex)
        if not url_override and not url and "res/raw/datalink.txt" in apk.namelist():
            raw = apk.read("res/raw/datalink.txt").decode("utf-8", "replace").strip()
            q = raw.rfind("?")
            if q >= 0:
                cand = raw[q + 1:].strip()
                if cand.startswith(("http://", "https://")):
                    url = cand
    final_url = url_override or url
    if not final_url:
        raise RuntimeError("CDN URL not found in APK (neither GameInstaller.<clinit> nor res/raw/datalink.txt)")
    return final_url, entries


def safe_target(out_dir: Path, name: str) -> Path:
    base = posixpath.basename(name.replace("\\", "/"))
    if not base or base in (".", ".."):
        raise RuntimeError(f"Invalid manifest entry name: {name!r}")
    return out_dir / base


def check_existing(out_dir: Path, entries: list[PackEntry]) -> tuple[list[PackEntry], list[PackEntry]]:
    valid: list[PackEntry] = []
    missing: list[PackEntry] = []
    for e in entries:
        target = safe_target(out_dir, e.name)
        if target.is_file() and target.stat().st_size == e.size:
            valid.append(e)
        else:
            missing.append(e)
    return valid, missing


def http_head_length(url: str) -> int | None:
    req = urllib.request.Request(url, method="HEAD", headers={"User-Agent": USER_AGENT})
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            cl = resp.headers.get("Content-Length")
            return int(cl) if cl and cl.isdigit() else None
    except Exception:
        return None


def download_pack_with_resume(url: str, part_path: Path) -> int:
    part_path.parent.mkdir(parents=True, exist_ok=True)
    expected_total = http_head_length(url)
    existing = part_path.stat().st_size if part_path.is_file() else 0
    if expected_total is not None:
        if existing > expected_total:
            part_path.unlink()
            existing = 0
        if existing == expected_total:
            print(f"Using cached {part_path} ({expected_total:,} bytes)")
            return expected_total

    headers = {"User-Agent": USER_AGENT}
    mode = "wb"
    if existing > 0:
        headers["Range"] = f"bytes={existing}-"
        mode = "ab"
        print(f"Resuming {url} from {existing:,} bytes ...")
    else:
        print(f"Downloading {url} ...")

    req = urllib.request.Request(url, headers=headers)
    try:
        resp_cm = urllib.request.urlopen(req, timeout=60)
    except urllib.error.HTTPError as exc:
        if exc.code == 416 and existing > 0:
            part_path.unlink(missing_ok=True)
            return download_pack_with_resume(url, part_path)
        raise

    with resp_cm as resp:
        if existing > 0 and resp.status == 200:
            existing = 0
            mode = "wb"
        if expected_total is None:
            cl = resp.headers.get("Content-Length")
            if cl and cl.isdigit():
                expected_total = int(cl)
        downloaded = existing
        t_start = time.monotonic()
        t_last = t_start
        with part_path.open(mode) as out:
            while True:
                buf = resp.read(CHUNK_SIZE)
                if not buf:
                    break
                out.write(buf)
                downloaded += len(buf)
                now = time.monotonic()
                if now - t_last >= 0.5 or (expected_total and downloaded >= expected_total):
                    elapsed = max(now - t_start, 1e-3)
                    rate = ((downloaded - existing) / (1024 * 1024)) / elapsed
                    if expected_total:
                        pct = (100.0 * downloaded) / expected_total
                        print(
                            f"\r  {downloaded / (1024 * 1024):6.1f} / {expected_total / (1024 * 1024):.1f} MiB "
                            f"({pct:5.1f}%, {rate:4.1f} MiB/s)   ",
                            end="",
                            flush=True,
                        )
                    else:
                        print(f"\r  {downloaded / (1024 * 1024):6.1f} MiB ({rate:4.1f} MiB/s)   ", end="", flush=True)
                    t_last = now
        print()

    final_sz = part_path.stat().st_size
    if expected_total is not None and final_sz != expected_total:
        raise RuntimeError(f"Download incomplete: got {final_sz} bytes, expected {expected_total}")
    return final_sz


def extract_zlib_pack(part_path: Path, entries: list[PackEntry], missing_set: set[str], out_dir: Path) -> None:
    total = len(entries)
    dec = zlib.decompressobj()
    idx = 0
    item_off = 0
    cur_fp = None
    cur_tmp: Path | None = None
    cur_target: Path | None = None

    def flush_zero():
        nonlocal idx, item_off
        while idx < total and entries[idx].size == 0:
            if entries[idx].name in missing_set:
                target = safe_target(out_dir, entries[idx].name)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(b"")
            idx += 1
            item_off = 0

    def route(data: bytes) -> None:
        nonlocal idx, item_off, cur_fp, cur_tmp, cur_target
        pos = 0
        mv = memoryview(data)
        while pos < len(data):
            flush_zero()
            if idx >= total:
                raise RuntimeError("Decompressed stream exceeds manifest size")
            entry = entries[idx]
            if cur_fp is None and entry.name in missing_set and item_off == 0:
                cur_target = safe_target(out_dir, entry.name)
                cur_target.parent.mkdir(parents=True, exist_ok=True)
                cur_tmp = cur_target.with_name(cur_target.name + ".tmp")
                cur_fp = cur_tmp.open("wb")
            take = min(entry.size - item_off, len(data) - pos)
            if cur_fp is not None and take > 0:
                cur_fp.write(mv[pos:pos + take])
            item_off += take
            pos += take
            if item_off == entry.size:
                if cur_fp is not None:
                    cur_fp.close()
                    cur_fp = None
                    os.replace(cur_tmp, cur_target)
                idx += 1
                item_off = 0
                if idx % 25 == 0 or idx == total:
                    print(f"\r  Unpacked {idx}/{total} files   ", end="", flush=True)
                flush_zero()

    try:
        with part_path.open("rb") as pf:
            while True:
                comp = pf.read(CHUNK_SIZE)
                if not comp:
                    break
                out = dec.decompress(comp)
                if out:
                    route(out)
        tail = dec.flush()
        if tail:
            route(tail)
    finally:
        if cur_fp is not None:
            cur_fp.close()
            if cur_tmp and cur_tmp.exists():
                cur_tmp.unlink(missing_ok=True)

    print()
    if idx != total:
        raise RuntimeError(f"Unpack truncated at entry {idx}/{total}")


def extract_apk_support_files(apk_path: Path, extract_dir: Path) -> int:
    extracted = 0
    with zipfile.ZipFile(apk_path, "r") as apk:
        for info in apk.infolist():
            if info.is_dir():
                continue
            name = info.filename
            if not (
                name.startswith("res/raw/")
                or name == "lib/armeabi/libasphalt5.so"
                or name == "classes.dex"
            ):
                continue
            dst = extract_dir / name
            if dst.is_file() and dst.stat().st_size == info.file_size:
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(apk.read(name))
            extracted += 1
    return extracted


def verify_sha256_manifest(out_dir: Path) -> tuple[int, int]:
    import hashlib

    manifest = ROOT / "analysis" / "data-manifest.sha256"
    if not manifest.is_file():
        return 0, 0
    ok = bad = 0
    for line in manifest.read_text(encoding="utf-8-sig").splitlines():
        line = line.strip()
        if not line:
            continue
        expected, rel = line.split(None, 1)
        p = out_dir / Path(rel).name
        if not p.is_file():
            bad += 1
            continue
        digest = hashlib.sha256(p.read_bytes()).hexdigest()
        if digest == expected:
            ok += 1
        else:
            bad += 1
    return ok, bad


def main() -> int:
    ap = argparse.ArgumentParser(description="Download and verify Asphalt 5 game data from an APK.")
    ap.add_argument("--edition", choices=["3.3.7", "3.4.1"], default="3.3.7", help="Asphalt 5 edition (default: 3.3.7)")
    ap.add_argument("--apk", help="Path to Asphalt 5 APK (defaults to auto-detect for edition)")
    ap.add_argument("--out", help="Output gamedata directory (default: gamedata or gamedata_341)")
    ap.add_argument(
        "--apk-extract",
        help="Output directory for res/raw/*, classes.dex, and libasphalt5.so",
    )
    ap.add_argument("--url", help="Override CDN pack URL from APK manifest")
    ap.add_argument("--verify-only", action="store_true", help="Verify files without downloading")
    ap.add_argument("--keep-part", action="store_true", help="Keep partial zip after unpack")
    args = ap.parse_args()

    default_out = ROOT / ("gamedata_341" if args.edition == "3.4.1" else "gamedata")
    default_extract = ROOT / "analysis" / ("apk_extract_341" if args.edition == "3.4.1" else "apk_extract")
    part_name = "Asphalt5_342.zip.part" if args.edition == "3.4.1" else "AndroidResources_PVRT.zip.part"

    apk_path = find_apk(args.apk, args.edition)
    if not apk_path:
        print(f"FAIL: No Asphalt 5 ({args.edition}) APK found. Pass --apk <path-to-apk>.")
        return 1

    out_dir = Path(args.out) if args.out else default_out
    if not out_dir.is_absolute():
        out_dir = (Path.cwd() / out_dir).resolve()
    extract_dir = Path(args.apk_extract) if args.apk_extract else default_extract
    if not extract_dir.is_absolute():
        extract_dir = (Path.cwd() / extract_dir).resolve()

    print(f"APK: {apk_path}")
    url, entries = load_manifest_from_apk(apk_path, args.url)
    uncomp_total = sum(e.size for e in entries)
    print(f"Manifest: {len(entries)} entries ({uncomp_total / (1024 * 1024):.2f} MiB uncompressed)")
    print(f"Server URL: {url}")

    valid, missing = check_existing(out_dir, entries)
    print(f"Existing check ({out_dir}): ok={len(valid)} missing_or_bad={len(missing)}")

    if args.verify_only:
        if out_dir == (ROOT / "gamedata").resolve():
            sha_ok, sha_bad = verify_sha256_manifest(out_dir)
            if sha_ok or sha_bad:
                print(f"SHA-256 manifest: ok={sha_ok} bad={sha_bad}")
                if sha_bad:
                    return 1
        return 0 if not missing else 1

    support_count = extract_apk_support_files(apk_path, extract_dir)
    if support_count:
        print(f"Extracted {support_count} support file(s) from APK into {extract_dir}")

    if missing:
        out_dir.mkdir(parents=True, exist_ok=True)
        part_path = ROOT / "build" / part_name
        download_pack_with_resume(url, part_path)
        extract_zlib_pack(part_path, entries, {e.name for e in missing}, out_dir)
        if not args.keep_part:
            part_path.unlink(missing_ok=True)

        valid, missing = check_existing(out_dir, entries)
        print(f"Post-install check: ok={len(valid)} missing_or_bad={len(missing)}")
        if missing:
            print(f"FAIL: {len(missing)} file(s) failed verification")
            return 1

    if out_dir == (ROOT / "gamedata").resolve():
        sha_ok, sha_bad = verify_sha256_manifest(out_dir)
        if sha_ok or sha_bad:
            print(f"SHA-256 manifest: ok={sha_ok} bad={sha_bad}")
            if sha_bad:
                return 1

    print("Game data installation and verification complete.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
