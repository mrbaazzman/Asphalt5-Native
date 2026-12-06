#!/usr/bin/env python3
"""Build build/guest.bin and resolve the Android libc/OpenSL data symbols."""
import argparse
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from elf_image import Image  # noqa: E402

# Guest data cells populated by runtime/guest_data.c above image_end (~0xb01da4)
SYMBOLS = {
    "_ctype_": 0xB80000,
    "_tolower_tab_": 0xB80200,
    "_toupper_tab_": 0xB80480,
    "__sF": 0xB82000,
    "__stack_chk_guard": 0xB82200,
    "__dso_handle": 0xB82204,
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--edition", choices=("3.3.7", "3.4.1", "3.2.4"), default="3.3.7")
    args = ap.parse_args()

    if args.edition == "3.4.1":
        so_rel = "analysis/apk_extract_341/lib/armeabi/libasphalt5.so"
        out_rel = "build/guest_341.bin"
    elif args.edition == "3.2.4":
        so_rel = "analysis/apk_extract_324/lib/armeabi-v7a/libasphalt5.so"
        out_rel = "build/guest_324.bin"
    else:
        so_rel = "analysis/apk_extract/lib/armeabi/libasphalt5.so"
        out_rel = "build/guest.bin"

    img = Image(ROOT / so_rel)
    img.apply_relocations()
    patched = 0
    for off, name, _rtype in getattr(img, "undefined_relocs", []):
        if name in SYMBOLS:
            struct.pack_into("<I", img.mem, off, SYMBOLS[name])
            patched += 1
    out = ROOT / out_rel
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(bytes(img.mem))
    print(f"patched {patched} data symbol slot(s); wrote {out} ({len(img.mem):,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
