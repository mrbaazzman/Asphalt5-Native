#!/usr/bin/env python3
"""Asphalt 5 HD icon builder (extracted from APK res/drawable-hdpi/icon.png) and PE checksum helper."""
import io
import zipfile
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent


def _load_apk_icon(edition: str = "3.3.7") -> Image.Image | None:
    """Load the highest-resolution Asphalt 5 icon from apk_extract or the APK."""
    if edition == "3.4.1":
        candidates = [
            ROOT / "analysis" / "apk_extract_341" / "res" / "drawable-hdpi" / "icon.png",
            ROOT / "analysis" / "apk_extract_341" / "res" / "drawable" / "icon.png",
        ]
        apk_candidates = [ROOT / "Asphalt 5 3.4.1.apk"] + sorted(ROOT.glob("*3.4.1*.apk"))
    elif edition == "3.2.4":
        candidates = [
            ROOT / "analysis" / "apk_extract_324" / "res" / "drawable-hdpi-v4" / "icon.png",
            ROOT / "analysis" / "apk_extract_324" / "res" / "drawable-hdpi" / "icon.png",
            ROOT / "analysis" / "apk_extract_324" / "res" / "drawable" / "icon.png",
        ]
        apk_candidates = [ROOT / "A5 3.2.4" / "Asphalt5 v3.2.4 SE pro.apk"] + sorted(ROOT.glob("*3.2.4*.apk"))
    else:
        candidates = [
            ROOT / "analysis" / "apk_extract" / "res" / "drawable-hdpi" / "icon.png",
            ROOT / "analysis" / "apk_extract" / "res" / "drawable" / "icon.png",
        ]
        apk_candidates = []
        exact = ROOT / "Asphalt 5 HD 3.3.7.apk"
        if exact.is_file():
            apk_candidates.append(exact)
        apk_candidates.extend(sorted(ROOT.glob("*3.3.7*.apk")))
    apk_candidates.extend(sorted(ROOT.glob("*.apk")))

    for path in candidates:
        if path.is_file():
            return Image.open(path).convert("RGBA")

    for apk_path in apk_candidates:
        if not apk_path.is_file():
            continue
        try:
            with zipfile.ZipFile(apk_path, "r") as zf:
                names = set(zf.namelist())
                for entry in (
                    "res/drawable-hdpi/icon.png",
                    "res/drawable-hdpi-v4/icon.png",
                    "res/drawable/icon.png",
                ):
                    if entry in names:
                        return Image.open(io.BytesIO(zf.read(entry))).convert("RGBA")
        except (OSError, zipfile.BadZipFile):
            continue
    return None


def build_clean_icon(ico_path: Path, edition: str = "3.3.7") -> None:
    """Generate a multi-size Windows icon from the Asphalt 5 APK icon."""
    ico_path.parent.mkdir(parents=True, exist_ok=True)
    ico_sizes = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
    img = _load_apk_icon(edition)
    if img is not None:
        if img.size != (256, 256):
            img = img.resize((256, 256), Image.LANCZOS)
        img.save(ico_path, format="ICO", sizes=ico_sizes)
        return

    size = 256
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    draw.rounded_rectangle(
        [16, 16, 240, 240], radius=44,
        fill=(14, 26, 46, 255), outline=(56, 182, 255, 255), width=8,
    )
    draw.rounded_rectangle([32, 32, 224, 224], radius=32, fill=(22, 38, 66, 255))
    draw.text((92, 76), "5", fill=(80, 210, 255, 255))
    img.save(ico_path, format="ICO", sizes=ico_sizes)


def apply_pe_checksum(exe_path: Path, os_major: int = 0) -> None:
    """Write an accurate PE optional header checksum (and optional OS version) in place."""
    import pefile

    pe = pefile.PE(str(exe_path))
    if os_major > 0:
        pe.OPTIONAL_HEADER.MajorOperatingSystemVersion = os_major
        pe.OPTIONAL_HEADER.MinorOperatingSystemVersion = 0
    pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
    data = pe.write()
    pe.close()
    exe_path.write_bytes(data)
