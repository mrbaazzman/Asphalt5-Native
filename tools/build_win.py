#!/usr/bin/env python3
"""Incremental native Windows build: compile only changed chunks/runtime files with MinGW."""
import argparse
import os
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hostinfo  # noqa: E402
import icon_util  # noqa: E402
import prereq  # noqa: E402
from pyrun import NO_WINDOW  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build" / "win"
PORTABLE = False

CHUNKS = sorted(ROOT.glob("build/link/chunk_*.c"))
RUNTIME = [
    ROOT / "runtime/main_win32.c",
    ROOT / "runtime/dispatch.c",
    ROOT / "runtime/imports.c",
    ROOT / "runtime/vfs.c",
    ROOT / "runtime/guest_data.c",
    ROOT / "runtime/java_bridge.c",
    ROOT / "runtime/platform_win32.c",
    ROOT / "runtime/controls.c",
    ROOT / "runtime/audio_win32.c",
    ROOT / "runtime/movie_win32.c",
    ROOT / "runtime/stb_vorbis.c",
    ROOT / "runtime/video.c",
    ROOT / "runtime/gl_win32.c",
    ROOT / "runtime/overrides.c",
    ROOT / "runtime/installer_win32.c",
    ROOT / "runtime/installer_gl.c",
    ROOT / "runtime/thread_win32.c",
    ROOT / "runtime/resolution.c",
]
TABLE = ROOT / "build/link/table.c"
SOURCES = CHUNKS + [TABLE] + RUNTIME
EXE = ROOT / "build" / "asphalt5_win.exe"

HEADERS = [
    ROOT / "runtime/cpu.h",
    ROOT / "runtime/mem.h",
    ROOT / "runtime/edition.h",
    ROOT / "runtime/imports_table.h",
    ROOT / "runtime/imports_table_341.h",
    ROOT / "runtime/imports_table_324.h",
    ROOT / "runtime/resolution.h",
    ROOT / "runtime/platform.h",
    ROOT / "runtime/controls.h",
    ROOT / "runtime/installer.h",
    ROOT / "runtime/video.h",
    ROOT / "runtime/thread_win32.h",
    ROOT / "runtime/audio_win32.h",
    ROOT / "runtime/movie_win32.h",
]

DEBUG = False
EDITION_FLAGS = []


def object_for(src: Path) -> Path:
    return OUT / (src.stem + ".o")


def stale(src: Path, obj: Path) -> bool:
    if not obj.exists():
        return True
    try:
        obj_time = obj.stat().st_mtime
    except OSError:
        return True
    if src.stat().st_mtime > obj_time:
        return True
    if src.parent.name == "runtime":
        for header in HEADERS:
            try:
                if header.exists() and header.stat().st_mtime > obj_time:
                    return True
            except OSError:
                return True
    return False


def windres() -> str:
    cc = Path(compiler())
    wr = cc.with_name("windres.exe" if sys.platform == "win32" else "windres")
    return str(wr) if wr.exists() else "windres"


def compile_res(rc: Path, obj: Path) -> int:
    rel_rc = os.path.relpath(rc, ROOT).replace("\\", "/")
    rel_inc = os.path.relpath(rc.parent, ROOT).replace("\\", "/")
    rel_obj = os.path.relpath(obj, ROOT).replace("\\", "/")
    cmd = [windres(), "-I", rel_inc, "-I", "build", rel_rc, "-O", "coff", "-o", rel_obj]
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       creationflags=NO_WINDOW)
    if p.returncode != 0:
        print(f"FAIL {rc}\n{p.stderr}\n{p.stdout}")
    return p.returncode


def compiler() -> str:
    if os.environ.get("CC"):
        return os.environ["CC"]
    found = shutil.which("gcc")
    if found:
        return found
    fetched = prereq.find_fetched("mingw")
    if fetched:
        for name in ("gcc.exe", "gcc"):
            candidate = fetched / "bin" / name
            if candidate.exists():
                return str(candidate)
    return "gcc"


def compile_one(src: Path):
    obj = object_for(src)
    if src.name == "table.c":
        cmd = [compiler(), "-std=c11", "-O0", "-Wall", "-Wextra", *EDITION_FLAGS,
               "-I", str(ROOT / "runtime"), "-c", str(src), "-o", str(obj)]
    else:
        opt = "-O3" if src.name in ("dispatch.c", "imports.c", "gl_win32.c", "main_win32.c", "overrides.c", "thread_win32.c") else "-O2"
        arch_flags = ["-march=x86-64", "-mtune=generic"] if PORTABLE else ["-march=native"]
        cmd = [compiler(), "-std=c11", opt, *arch_flags, "-Wall", "-Wextra", *EDITION_FLAGS,
               "-I", str(ROOT / "runtime"), "-c", str(src), "-o", str(obj)]
    if DEBUG:
        cmd.insert(4, "-g")
    p = subprocess.run(cmd, capture_output=True, text=True,
                       creationflags=NO_WINDOW)
    return src, p.returncode, p.stderr, p.stdout


def main() -> int:
    global DEBUG, OUT, EXE, PORTABLE, CHUNKS, TABLE, SOURCES, EDITION_FLAGS
    ap = argparse.ArgumentParser()
    ap.add_argument("--edition", choices=("3.3.7", "3.4.1", "3.2.4"), default="3.3.7",
                    help="Asphalt 5 edition to build")
    ap.add_argument("--force", action="store_true", help="recompile and relink everything")
    ap.add_argument("--jobs", type=int, default=0,
                    help="parallel compile jobs (default: as many as free memory allows)")
    ap.add_argument("--debug", action="store_true",
                    help="build with debug info")
    ap.add_argument("--portable", action="store_true",
                    help="compile baseline x86-64 (SSE2, no AVX2) to build/release/")
    ap.add_argument("--console", action="store_true",
                    help="keep console window instead of Win32 GUI (-mwindows)")
    args = ap.parse_args()
    DEBUG = args.debug
    PORTABLE = args.portable
    if args.edition == "3.4.1":
        EDITION_FLAGS = ["-DEDITION_341"]
        CHUNKS = sorted(ROOT.glob("build_341/link/chunk_*.c"))
        TABLE = ROOT / "build_341/link/table.c"
        SOURCES = CHUNKS + [TABLE] + RUNTIME
        OUT = ROOT / "build_341" / ("win_portable" if PORTABLE else "win")
        EXE = ROOT / ("build/release/asphalt5_341_win.exe" if PORTABLE else "build/asphalt5_341_win.exe")
        ico_path = ROOT / "build" / "asphalt5_341_icon.ico"
        rc_path = ROOT / "runtime" / "asphalt5_341.rc"
        manifest_path = ROOT / "runtime" / "asphalt5_341.manifest"
        res_obj = OUT / "asphalt5_341_res.o"
    elif args.edition == "3.2.4":
        EDITION_FLAGS = ["-DEDITION_324"]
        CHUNKS = sorted(ROOT.glob("build_324/link/chunk_*.c"))
        TABLE = ROOT / "build_324/link/table.c"
        SOURCES = CHUNKS + [TABLE] + RUNTIME
        OUT = ROOT / "build_324" / ("win_portable" if PORTABLE else "win")
        EXE = ROOT / ("build/release/asphalt5_324_win.exe" if PORTABLE else "build/asphalt5_324_win.exe")
        ico_path = ROOT / "build" / "asphalt5_324_icon.ico"
        rc_path = ROOT / "runtime" / "asphalt5_324.rc"
        manifest_path = ROOT / "runtime" / "asphalt5_324.manifest"
        res_obj = OUT / "asphalt5_324_res.o"
    else:
        EDITION_FLAGS = []
        if PORTABLE:
            OUT = ROOT / "build" / "win_portable"
            EXE = ROOT / "build" / "release" / "asphalt5_win.exe"
        ico_path = ROOT / "build" / "asphalt5_icon.ico"
        rc_path = ROOT / "runtime" / "asphalt5.rc"
        manifest_path = ROOT / "runtime" / "asphalt5.manifest"
        res_obj = OUT / "asphalt5_res.o"
    EXE.parent.mkdir(parents=True, exist_ok=True)
    OUT.mkdir(parents=True, exist_ok=True)
    if not args.jobs:
        args.jobs = hostinfo.jobs()
        print(f"host: {hostinfo.describe()}")

    icon_util_py = ROOT / "tools" / "icon_util.py"
    if not ico_path.exists() or icon_util_py.stat().st_mtime > ico_path.stat().st_mtime:
        icon_util.build_clean_icon(ico_path, args.edition)
    if rc_path.exists() and (args.force or not res_obj.exists() or
                             rc_path.stat().st_mtime > res_obj.stat().st_mtime or
                             (manifest_path.exists() and manifest_path.stat().st_mtime > res_obj.stat().st_mtime) or
                             ico_path.stat().st_mtime > res_obj.stat().st_mtime):
        if compile_res(rc_path, res_obj) != 0:
            return 1

    dirty = [src for src in SOURCES if args.force or stale(src, object_for(src))]
    if dirty:
        print(f"compiling {len(dirty)} of {len(SOURCES)} source(s) with {args.jobs} workers")
        failures = []
        with ThreadPoolExecutor(max_workers=max(1, min(args.jobs, len(dirty)))) as pool:
            for src, rc, err, out in pool.map(compile_one, dirty):
                if rc != 0:
                    failures.append((src, err, out))
        if failures:
            for src, err, out in failures[:5]:
                print(f"FAIL {src}\n{err[:3000]}\n{out[:1000]}")
            return 1
        print(f"compiled {len(dirty)} source(s)")
    else:
        print(f"all {len(SOURCES)} objects are up to date")

    objects = [object_for(src) for src in SOURCES]
    missing = [str(obj) for obj in objects if not obj.exists()]
    if missing:
        print(f"missing object(s): {', '.join(missing[:5])}")
        return 1

    exe_time = EXE.stat().st_mtime if EXE.exists() else -1.0
    res_inputs = [res_obj] if res_obj.exists() else []
    need_link = args.force or not EXE.exists() or any(
        obj.stat().st_mtime > exe_time for obj in objects + res_inputs)
    if not need_link:
        print(f"up to date: {EXE}")
        return 0

    print(f"linking {EXE.name}")
    link_cmd = [compiler(), *( [] if args.console else ["-mwindows"] ),
                *(str(obj) for obj in objects + res_inputs),
                "-o", str(EXE), "-static",
                "-Wl,--major-os-version,6,--minor-os-version,0",
                "-Wl,--major-subsystem-version,6,--minor-subsystem-version,0",
                "-Wl,--dynamicbase,--high-entropy-va,--nxcompat,--tsaware",
                *([] if DEBUG else ["-s"]),
                "-lm", "-lgdi32", "-luser32", "-lwinmm", "-lole32", "-luuid",
                "-lmfreadwrite", "-lmfplat", "-lmfuuid"]
    if DEBUG:
        link_cmd.insert(1, "-g")
    link = subprocess.run(link_cmd, capture_output=True, text=True,
                          creationflags=NO_WINDOW)
    if link.returncode != 0:
        print("LINK FAILED")
        if "Permission denied" in link.stderr or "cannot open output file" in link.stderr:
            print("The executable is probably running; stop asphalt6_win.exe and retry.")
        print(link.stderr[:5000])
        return 1
    icon_util.apply_pe_checksum(EXE)
    print(f"linked {EXE}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
