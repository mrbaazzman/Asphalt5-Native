#!/usr/bin/env python3
"""Builds the hardened x64 .NET 4 WinForms multi-edition installer for Asphalt 5 via csc.exe."""
import argparse
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prereq  # noqa: E402
from icon_util import apply_pe_checksum, build_clean_icon  # noqa: E402
from pyrun import NO_WINDOW  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def find_csc() -> Path:
    if os.environ.get("CSC"):
        return Path(os.environ["CSC"])
    for pat in (
        r"C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe",
        r"C:\Windows\Microsoft.NET\Framework\v4.0.30319\csc.exe",
    ):
        p = Path(pat)
        if p.exists():
            return p
    found = shutil.which("csc.exe")
    if found:
        return Path(found)
    raise FileNotFoundError("Could not locate Microsoft .NET csc.exe")


def find_windres() -> str:
    found = shutil.which("windres")
    if found:
        return found
    fetched = prereq.find_fetched("mingw")
    if fetched:
        for name in ("windres.exe", "windres"):
            cand = fetched / "bin" / name
            if cand.exists():
                return str(cand)
    raise FileNotFoundError("Could not locate windres")


def write_payload_zip(zip_path: Path, payload_items, compressed: bool) -> None:
    comp = zipfile.ZIP_DEFLATED if compressed else zipfile.ZIP_STORED
    kwargs = {"compresslevel": 6} if compressed else {}
    with zipfile.ZipFile(zip_path, "w", compression=comp, **kwargs) as zf:
        for name, src in payload_items:
            zf.write(src, name)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "build" / "installer"),
                    help="Output directory for Asphalt5_Installer.exe")
    ap.add_argument("--package", choices=("rsrc-stored", "rsrc-zip", "zip", "raw", "split"),
                    default="rsrc-stored",
                    help="Packaging mode (default rsrc-stored keeps .text tiny & entropy natural)")
    ap.add_argument("--rebuild-game", action="store_true",
                    help="Rebuild portable EXEs for all editions (3.3.7, 3.4.1, 3.2.4) before packaging")
    args = ap.parse_args()

    editions = [
        ("3.3.7", ROOT / "build" / "release" / "asphalt5_win.exe",     "Asphalt5_337.exe", ROOT / "build" / "guest.bin",     "guest.bin"),
        ("3.4.1", ROOT / "build" / "release" / "asphalt5_341_win.exe", "Asphalt5_341.exe", ROOT / "build" / "guest_341.bin", "guest_341.bin"),
        ("3.2.4", ROOT / "build" / "release" / "asphalt5_324_win.exe", "Asphalt5_324.exe", ROOT / "build" / "guest_324.bin", "guest_324.bin"),
    ]

    for ed_id, exe_path, _, _, _ in editions:
        if args.rebuild_game or not exe_path.exists():
            rc = subprocess.run(
                [sys.executable, str(ROOT / "tools" / "build_win.py"), "--edition", ed_id, "--portable"],
                cwd=ROOT,
            ).returncode
            if rc != 0:
                return rc

    payload_items = []
    for _, exe_path, pkg_exe_name, guest_path, pkg_guest_name in editions:
        payload_items.append((pkg_exe_name, exe_path))
        payload_items.append((pkg_guest_name, guest_path))

    for dll in ("libEGL.dll", "libGLESv2.dll", "d3dcompiler_47.dll"):
        payload_items.append((dll, ROOT / "build" / dll))

    for name, src in payload_items:
        if not src.exists():
            print(f"ERROR missing runtime file for {name}: {src}")
            return 1

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    payload_dir = out_dir / "payload"

    icon_path = ROOT / "build" / "installer_icon.ico"
    build_clean_icon(icon_path, "3.3.7")

    csc = find_csc()
    fx_dir = csc.parent
    setup_exe = out_dir / "Asphalt5_Installer.exe"
    src_cs = ROOT / "installer" / "Program.cs"
    manifest = ROOT / "installer" / "setup.manifest"
    rc_file = ROOT / "installer" / "setup.rc"
    res_file = ROOT / "build" / "setup.res"
    zip_stage = ROOT / "build" / "installer_payload.zip"

    res_flags = []
    win32_flags = []
    if args.package in ("rsrc-stored", "rsrc-zip"):
        if payload_dir.exists():
            shutil.rmtree(payload_dir)
        write_payload_zip(zip_stage, payload_items, compressed=(args.package == "rsrc-zip"))
        rc_rel = os.path.relpath(rc_file, ROOT)
        res_rel = os.path.relpath(res_file, ROOT)
        wr = subprocess.run(
            [find_windres(), "-I", "installer", "-I", "build", "-DINCLUDE_RCDATA",
             rc_rel, "-O", "res", "-o", res_rel],
            cwd=ROOT, capture_output=True, text=True, creationflags=NO_WINDOW,
        )
        if wr.returncode != 0:
            print(f"FAIL windres\n{wr.stdout}\n{wr.stderr}")
            return 1
        win32_flags = [f"/win32res:{res_file}"]
    elif args.package == "zip":
        if payload_dir.exists():
            shutil.rmtree(payload_dir)
        write_payload_zip(zip_stage, payload_items, compressed=True)
        res_flags = [f"/resource:{zip_stage},Asphalt5.Payload.zip"]
        win32_flags = [f"/win32icon:{icon_path}", f"/win32manifest:{manifest}"]
    elif args.package == "raw":
        if payload_dir.exists():
            shutil.rmtree(payload_dir)
        res_flags = [f"/resource:{src},Asphalt5.Payload.{name}" for name, src in payload_items]
        win32_flags = [f"/win32icon:{icon_path}", f"/win32manifest:{manifest}"]
    else:
        payload_dir.mkdir(parents=True, exist_ok=True)
        for name, src in payload_items:
            dst = payload_dir / name
            if not dst.exists() or src.stat().st_size != dst.stat().st_size or src.stat().st_mtime > dst.stat().st_mtime:
                shutil.copy2(src, dst)
        win32_flags = [f"/win32icon:{icon_path}", f"/win32manifest:{manifest}"]

    cmd = [
        str(csc),
        "/nologo",
        "/target:winexe",
        "/platform:x64",
        "/subsystemversion:6.00",
        "/highentropyva+",
        "/optimize+",
        "/debug-",
        *win32_flags,
        f"/out:{setup_exe}",
        f"/lib:{fx_dir}",
        "/r:System.dll",
        "/r:System.Drawing.dll",
        "/r:System.Windows.Forms.dll",
        "/r:System.IO.Compression.dll",
        "/r:System.IO.Compression.FileSystem.dll",
        *res_flags,
        str(src_cs),
    ]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, creationflags=NO_WINDOW)
    if r.returncode != 0:
        print(f"FAIL csc\n{r.stdout}\n{r.stderr}")
        return 1

    apply_pe_checksum(setup_exe, os_major=6)

    print(f"built {args.package} {setup_exe} ({setup_exe.stat().st_size:,} B via {csc})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
