#!/usr/bin/env python3
"""Standalone Witchbrew builder for Nintendo Switch (independent of build.sh).

Supports Linux and MSYS2 UCRT64. Prints clean custom progress logs and writes
detailed tool output to switch/build/log/.
"""

import argparse
import concurrent.futures
import os
import platform
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SW = ROOT / "switch"
HERE = SW / "toolchain"
WORK = Path(os.environ.get("WORK", SW / "build")).resolve()
WRAP = WORK / "wrap"
LIB_DIR = WORK / "lib"
OBJ_DIR = WORK / "obj"
PC_DIR = WORK / "pc"
LOG_DIR = WORK / "log"
SYSROOT = WORK / "sysroot" / "aarch64-none-elf"
NX_DIR = WORK / "libnx" / "nx"

REPOS = {
    "newlib": ("https://github.com/devkitPro/newlib", "57bd8e1ade3cf46d2e61a72516ac8bfaf8fdfd62"),
    "libnx": ("https://github.com/switchbrew/libnx", "846b36ed45ee65afaafc683edc77cb115b58c689"),
    "mesa": ("https://github.com/devkitPro/mesa", "05fc4b1d449b8fe12cf1a47b46c4a1c1f4e4e3a6"),
    "libdrm_nouveau": ("https://github.com/devkitPro/libdrm_nouveau", "137265185c95cf58ce94c7afecba14f895dac2a7"),
    "switch-tools": ("https://github.com/switchbrew/switch-tools", "22756068dd0ed6ff9734c59cb4f99ebd3f62555b"),
    "lz4": ("https://github.com/lz4/lz4", "401e54b2d456bb3f65907fec80fc9e7ab5ee5f6a"),
}
LIBJNIVM_REPO = ("https://github.com/ChristopherHX/libjnivm", "f24b98c198fcc5c59a68d1efadd3f5791eb01c2e")
NATIVE_FILES = [
    "accessibility", "android_classes", "audio_classes", "battery", "clipboard",
    "cookies", "deeplink", "game_activity", "init_params", "jni_shim",
    "legacy_stdio", "local_storage", "opensles", "permissions_transport",
    "platform_classes", "quote_interface", "unanswered_classes",
]
ALL_STAGES = ["tools", "newlib", "runtime", "mesa", "port"]


def is_win() -> bool:
    s = platform.system().lower()
    return any(x in s for x in ("mingw", "msys", "cygwin")) or bool(os.environ.get("MSYSTEM"))


def say(msg: str) -> None:
    print(f"[witchbrew] {msg}", flush=True)


def posix(p: Path) -> str:
    return p.as_posix()


def find_zig_dir() -> str:
    z = shutil.which("zig")
    if z:
        return Path(z).resolve().parent.as_posix()
    try:
        import ziglang
        return Path(ziglang.__file__).resolve().parent.as_posix()
    except Exception:
        raise SystemExit("[witchbrew] zig not found. Install zig (MSYS2: pacman -S --needed mingw-w64-ucrt-x86_64-zig)")


def base_env(zig_dir: str | None = None) -> dict[str, str]:
    env = os.environ.copy()
    env["W"] = posix(WORK)
    env["HERE"] = posix(HERE)
    env["PATH"] = os.pathsep.join([str(WRAP), env.get("PATH", "")])
    if zig_dir:
        env["Z"] = zig_dir
        env["ZIG_GLOBAL_CACHE_DIR"] = posix(WORK / "zc")
        env["ZIG_LOCAL_CACHE_DIR"] = posix(WORK / "zc")
    return env


def run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None, log_path: Path | None = None) -> None:
    if log_path:
        log_path.parent.mkdir(parents=True, exist_ok=True)
        with log_path.open("a", encoding="utf-8", errors="replace") as lf:
            proc = subprocess.run(cmd, cwd=cwd, env=env, stdout=lf, stderr=subprocess.STDOUT)
    else:
        proc = subprocess.run(cmd, cwd=cwd, env=env)
    if proc.returncode != 0:
        raise RuntimeError(f"command failed ({proc.returncode}): {' '.join(cmd)}")


def fetch(name: str, url: str, commit: str) -> None:
    dst = WORK / name
    if dst.exists():
        r = subprocess.run(["git", "-C", str(dst), "rev-parse", "HEAD"], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip() == commit:
            say(f"  [skip] {name} already at {commit[:8]}")
            return
        shutil.rmtree(dst)
    say(f"  [fetch] {name} @ {commit[:8]}...")
    dst.mkdir(parents=True, exist_ok=True)
    run(["git", "init", "-q", str(dst)])
    run(["git", "-C", str(dst), "fetch", "-q", "--depth", "1", url, commit])
    run(["git", "-C", str(dst), "checkout", "-q", "FETCH_HEAD"])


def write_shims() -> None:
    WRAP.mkdir(parents=True, exist_ok=True)
    tool = posix(HERE / "wrap" / "tool")
    for t in ["gcc", "g++", "cc", "as", "ld", "ar", "ranlib", "strip"]:
        p = WRAP / f"aarch64-none-elf-{t}"
        p.write_text(f'#!/bin/sh\nTOOL_NAME=aarch64-none-elf-{t} exec "{tool}" "$@"\n', encoding="utf-8")
        p.chmod(0o755)
    for t in ["mcc", "mc++"]:
        p = WRAP / t
        p.write_text(f'#!/bin/sh\nTOOL_NAME={t} exec "{tool}" "$@"\n', encoding="utf-8")
        p.chmod(0o755)
    pkg = WRAP / "pkgconf"
    pkg.write_text(f'#!/bin/sh\nexec python3 "{posix(HERE / "wrap" / "pkgconf")}" "$@"\n', encoding="utf-8")
    pkg.chmod(0o755)


def compile_batch(sources: list[Path], base: Path, obj_dir: Path, flags: list[str], env: dict[str, str], force: bool = False) -> None:
    obj_dir.mkdir(parents=True, exist_ok=True)
    jobs = max(1, os.cpu_count() or 2)
    todo: list[tuple[Path, Path]] = []
    for src in sources:
        rel = str(src.relative_to(base)).replace("/", "__").replace("\\", "__").replace(" ", "_")
        out = obj_dir / f"{rel}.o"
        if not force and out.exists() and out.stat().st_mtime >= src.stat().st_mtime:
            continue
        todo.append((src, out))
    if not todo:
        return
    say(f"  [cc] compiling {len(todo)} files into obj/{obj_dir.name}/ ({jobs} threads)")

    def one(item: tuple[Path, Path]) -> str | None:
        src, out = item
        compiler = "mc++" if src.suffix == ".cpp" else "mcc"
        cmd = ["sh", posix(WRAP / compiler), "-c", posix(src), "-o", posix(out), *flags]
        r = subprocess.run(cmd, env=env, capture_output=True, text=True, errors="replace")
        if r.returncode != 0:
            if out.exists():
                out.unlink()
            return f"FAILED {src}\n{r.stderr[:600]}"
        return None

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        for err in ex.map(one, todo):
            if err:
                raise RuntimeError(err)


def stage_tools(env: dict[str, str]) -> None:
    write_shims()
    for name, (url, commit) in REPOS.items():
        fetch(name, url, commit)

    jni_dst = WORK / "libjnivm"
    if (jni_dst / "src").exists():
        say("  [skip] libjnivm already present")
    else:
        local_jni = ROOT / "third_party" / "libjnivm"
        if (local_jni / "src").exists():
            say("  [copy] third_party/libjnivm -> switch/build/libjnivm")
            if jni_dst.exists():
                shutil.rmtree(jni_dst)
            shutil.copytree(local_jni, jni_dst, ignore=shutil.ignore_patterns(".git"))
        else:
            fetch("libjnivm", *LIBJNIVM_REPO)
        patch_file = ROOT / "patches" / "0009-libjnivm-say-what-was-not-found.patch"
        if patch_file.exists():
            run(["patch", "-s", "-d", str(jni_dst), "-p1", "-i", str(patch_file)])

    libnx_mark = WORK / "libnx" / ".patched"
    if not libnx_mark.exists():
        say("  [patch] libnx-clang.patch")
        run(["git", "-C", str(WORK / "libnx"), "apply", str(HERE / "patches" / "libnx-clang.patch")])
        libnx_mark.touch()

    mesa_mark = WORK / "mesa" / ".patched"
    if not mesa_mark.exists():
        for p in ["gl_XML", "glX_XML"]:
            say(f"  [patch] mesa-{p}.patch")
            run(["patch", "-s", "-d", str(WORK / "mesa"), "-p1", "-i", str(HERE / "patches" / f"mesa-{p}.patch")])
        mesa_mark.touch()

    gcc = shutil.which("gcc") or "gcc"
    say("  [build] nacptool & elf2nro")
    run([gcc, "-O2", "-w", "-o", str(WRAP / "nacptool"), str(WORK / "switch-tools" / "src" / "nacptool.c")], env=env)
    st_src = WORK / "switch-tools" / "src"
    run([
        gcc, "-O2", "-w", f"-I{WORK / 'lz4' / 'lib'}",
        "-o", str(WRAP / "elf2nro"),
        str(st_src / "elf2nro.c"), str(st_src / "romfs.c"), str(st_src / "filepath.c"),
        str(WORK / "lz4" / "lib" / "lz4.c"),
    ], env=env)


def stage_newlib(env: dict[str, str]) -> None:
    if (SYSROOT / "lib" / "libc.a").exists():
        say("  [skip] newlib already built")
        return
    obj = OBJ_DIR / "newlib"
    obj.mkdir(parents=True, exist_ok=True)
    doc = WORK / "newlib" / "libgloss" / "doc"
    doc.mkdir(parents=True, exist_ok=True)
    (doc / "porting.info").touch()
    log = LOG_DIR / "newlib.log"
    say("  [configure] newlib")
    run([
        "sh", "../../newlib/configure",
        "--disable-newlib-supplied-syscalls", "--enable-newlib-mb",
        "--disable-newlib-wide-orient", "--enable-newlib-register-fini",
        "--disable-multilib", "--target=aarch64-none-elf",
        f"--prefix={posix(WORK / 'sysroot')}",
        "CFLAGS_FOR_TARGET=-O2 -w -ffunction-sections -fdata-sections -fPIC -march=armv8-a+crc+crypto",
        "CFLAGS=-O1 -w", "MAKEINFO=true",
    ], cwd=obj, env=env, log_path=log)
    jobs = str(max(1, os.cpu_count() or 2))
    say("  [make] newlib")
    run(["make", f"-j{jobs}", "MAKEINFO=true"], cwd=obj, env=env, log_path=log)
    run(["make", "install", "MAKEINFO=true"], cwd=obj, env=env, log_path=log)


def stage_runtime(env: dict[str, str], zig_dir: str) -> None:
    zig = str(Path(zig_dir) / ("zig.exe" if (Path(zig_dir) / "zig.exe").exists() else "zig"))
    LIB_DIR.mkdir(parents=True, exist_ok=True)
    OBJ_DIR.mkdir(parents=True, exist_ok=True)

    say("  [build] compiler_rt (librt.a)")
    run([
        zig, "build-lib", "-target", "aarch64-freestanding-none", "-O", "ReleaseSmall", "-fPIC",
        "--cache-dir", posix(WORK / "zc"), "--global-cache-dir", posix(WORK / "zc"),
        "--name", "rt", f"-femit-bin={posix(LIB_DIR / 'librt.a')}", f"{zig_dir}/lib/compiler_rt.zig",
    ], env=env)

    run(["sh", posix(WRAP / "mcc"), "-c", posix(HERE / "crt.c"), "-o", posix(OBJ_DIR / "crt.o"), "-std=gnu17", "-O2", "-D_GNU_SOURCE"], env=env)
    (OBJ_DIR / "default_font_bin.h").write_text(
        "#include <stddef.h>\n#include <stdint.h>\n"
        "extern const uint8_t default_font_bin[], default_font_bin_end[]; extern const uint32_t default_font_bin_size;\n",
        encoding="utf-8",
    )
    font_s = OBJ_DIR / "font.s"
    font_s.write_text(
        ".section .rodata\n.balign 8\n.global default_font_bin, default_font_bin_end, default_font_bin_size\n"
        f'default_font_bin:\n.incbin "{posix(NX_DIR / "data" / "default_font.bin")}"\n'
        "default_font_bin_end:\n.balign 4\ndefault_font_bin_size: .word default_font_bin_end - default_font_bin\n",
        encoding="utf-8",
    )
    (OBJ_DIR / "libnx").mkdir(parents=True, exist_ok=True)
    run(["sh", posix(WRAP / "aarch64-none-elf-gcc"), "-c", posix(font_s), "-o", posix(OBJ_DIR / "libnx" / "font.o")], env=env)

    libnx_srcs = [p for p in (NX_DIR / "source").rglob("*") if p.suffix in (".c", ".s")]
    compile_batch(libnx_srcs, NX_DIR / "source", OBJ_DIR / "libnx", [
        "-O2", "-w", "-mtune=cortex-a57", "-DLIBNX_NO_DEPRECATION",
        f"-I{posix(NX_DIR / 'include')}", f"-I{posix(NX_DIR / 'include' / 'switch')}", f"-I{posix(OBJ_DIR)}",
    ], env)

    cxx_list = [line.strip() for line in (HERE / "cxx-sources.txt").read_text(encoding="utf-8").splitlines() if line.strip()]
    zlib = Path(zig_dir) / "lib"
    unwind_srcs = [zlib / s for s in cxx_list if s.startswith("libunwind")]
    cxx_srcs = [zlib / s for s in cxx_list if s.startswith("libcxx/")]
    abi_srcs = [zlib / s for s in cxx_list if s.startswith("libcxxabi/")]
    compile_batch(unwind_srcs, zlib, OBJ_DIR / "cxx", [
        "-O2", "-w", "-fexceptions", "-funwind-tables", "-D_LIBUNWIND_IS_BAREMETAL",
        "-D_LIBUNWIND_IS_NATIVE_ONLY", "-D__eh_frame_start=__witchbrew_eh_start",
        "-D__eh_frame_end=__witchbrew_eh_end", f"-I{posix(zlib / 'libunwind' / 'include')}",
    ], env)
    cxx_flags = [
        "-std=c++23", "-O2", "-w", "-fexceptions", "-frtti", "-funwind-tables",
        "-D_GNU_SOURCE", "-DLIBCXX_BUILDING_LIBCXXABI",
        f"-I{posix(zlib / 'libcxx' / 'src')}", f"-I{posix(zlib / 'libcxx' / 'libc')}", f"-I{posix(zlib / 'libcxxabi' / 'src')}",
    ]
    compile_batch(cxx_srcs, zlib, OBJ_DIR / "cxx", cxx_flags + ["-D_LIBCPP_BUILDING_LIBRARY", "-DLIBCPP_BUILDING_LIBRARY"], env)
    compile_batch(abi_srcs, zlib, OBJ_DIR / "cxx", cxx_flags + [
        "-D_LIBCXXABI_BUILDING_LIBRARY", "-D_LIBCPP_ENABLE_CXX17_REMOVED_UNEXPECTED_FUNCTIONS",
        "-DLIBCXXABI_USE_LLVM_UNWINDER=1",
    ], env)

    say("  [ar] libnx.a & libcxx.a")
    for lib, folder in [("libnx.a", "libnx"), ("libcxx.a", "cxx")]:
        out = LIB_DIR / lib
        if out.exists():
            out.unlink()
        objs = [posix(p) for p in sorted((OBJ_DIR / folder).glob("*.o"))]
        run(["sh", posix(WRAP / "aarch64-none-elf-ar"), "rcs", posix(out), *objs], env=env)


def stage_mesa(env: dict[str, str]) -> None:
    drm_src = WORK / "libdrm_nouveau" / "source"
    compile_batch(list(drm_src.glob("*.c")), drm_src, OBJ_DIR / "drm", [
        "-std=gnu11", "-O2", "-w", f"-I{posix(WORK / 'libdrm_nouveau' / 'include')}",
    ], env)
    drm_a = LIB_DIR / "libdrm_nouveau.a"
    if drm_a.exists():
        drm_a.unlink()
    run(["sh", posix(WRAP / "aarch64-none-elf-ar"), "rcs", posix(drm_a), *[posix(p) for p in sorted((OBJ_DIR / "drm").glob("*.o"))]], env=env)

    PC_DIR.mkdir(parents=True, exist_ok=True)
    (PC_DIR / "libdrm_nouveau.pc").write_text(
        f"Name: libdrm_nouveau\nDescription: nouveau over nvservices\nVersion: 9.9.99\n"
        f"Libs: -L{posix(LIB_DIR)} -ldrm_nouveau\nCflags: -I{posix(WORK / 'libdrm_nouveau' / 'include')}\n",
        encoding="utf-8",
    )

    cross = WORK / "cross.txt"
    if is_win():
        cross.write_text(
            f"[binaries]\nc = ['sh', '{posix(WRAP / 'mcc')}']\ncpp = ['sh', '{posix(WRAP / 'mc++')}']\n"
            f"ar = ['sh', '{posix(WRAP / 'aarch64-none-elf-ar')}']\nstrip = 'true'\n"
            f"pkg-config = ['sh', '{posix(WRAP / 'pkgconf')}']\n[properties]\nneeds_exe_wrapper = true\n"
            "[built-in options]\nc_args = ['-DHAVE_TIMESPEC_GET', '-w']\ncpp_args = ['-DHAVE_TIMESPEC_GET', '-w']\n"
            "[host_machine]\nsystem = 'horizon'\ncpu_family = 'aarch64'\ncpu = 'cortex-a57'\nendian = 'little'\n",
            encoding="utf-8",
        )
    else:
        cross.write_text(
            f"[binaries]\nc = '{posix(WRAP / 'mcc')}'\ncpp = '{posix(WRAP / 'mc++')}'\n"
            f"ar = '{posix(WRAP / 'aarch64-none-elf-ar')}'\nstrip = '/bin/true'\n"
            f"pkg-config = '{posix(WRAP / 'pkgconf')}'\n[properties]\nneeds_exe_wrapper = true\n"
            "[built-in options]\nc_args = ['-DHAVE_TIMESPEC_GET', '-w']\ncpp_args = ['-DHAVE_TIMESPEC_GET', '-w']\n"
            "[host_machine]\nsystem = 'horizon'\ncpu_family = 'aarch64'\ncpu = 'cortex-a57'\nendian = 'little'\n",
            encoding="utf-8",
        )

    mesa_obj = OBJ_DIR / "mesa"
    log = LOG_DIR / "mesa.log"
    if not (mesa_obj / "build.ninja").exists():
        say("  [meson] configuring Mesa")
        menv = env.copy()
        menv["MSYS2_ARG_CONV_EXCL"] = "--prefix="
        prefix = posix(WORK / "mesa-out")
        if is_win() and len(prefix) >= 2 and prefix[1] == ":":
            prefix = prefix[2:]
        run([
            "meson", "setup", "--buildtype=plain", "--optimization=2", "-Dlmsensors=false",
            f"--cross-file={posix(cross)}", "--default-library=static", "-Db_ndebug=true",
            f"--prefix={prefix}", "--libdir=lib", str(mesa_obj), str(WORK / "mesa"),
        ], env=menv, log_path=log)
    say("  [ninja] building & installing Mesa")
    run(["ninja", "-C", str(mesa_obj), "install"], env=env, log_path=log)

    if is_win() and not (WORK / "mesa-out" / "include" / "EGL" / "egl.h").exists():
        alt = Path("C:/") / str(WORK / "mesa-out").lstrip("/").replace("C:/msys64/", "")
        if (alt / "include" / "EGL" / "egl.h").exists():
            say(f"  [copy] {alt} -> {WORK / 'mesa-out'}")
            shutil.copytree(alt, WORK / "mesa-out", dirs_exist_ok=True)


def stage_port(env: dict[str, str], zig_dir: str, emulator: bool) -> None:
    emu_suf = "-emulator" if emulator else ""
    out_name = f"witchbrew{emu_suf}"
    emu_def = ["-DWITCHBREW_EMULATOR"] if emulator else []

    c_flags = [
        "-std=gnu17", "-fno-builtin-memset", "-O2", "-Wall", "-Wextra",
        "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-DWITCHBREW_MESA",
        *emu_def, f"-I{posix(SW / 'compat')}", f"-I{posix(WORK / 'mesa-out' / 'include')}",
    ]
    src_dir = SW / "source"
    compile_batch(list(src_dir.glob("*.c")) + list(src_dir.glob("*.s")), src_dir, OBJ_DIR / f"port{emu_suf}", c_flags, env, force=True)

    j_flags = [
        f"-I{posix(SW / 'compat')}", "-std=c++17", "-include", "exception", "-O2", "-w",
        "-fexceptions", "-frtti", "-funwind-tables", "-D_GNU_SOURCE", "-DHAVE_LOGGER",
        "-DJNI_DEBUG", "-DEnableJNIVMGC", "-DJNIVM_FAKE_JNI_SYNTAX=0",
        f"-I{posix(WORK / 'libjnivm' / 'include')}", f"-I{posix(ROOT / 'native' / 'jnivm_logger')}",
        f"-I{posix(ROOT / 'native')}",
    ]
    jni_src = WORK / "libjnivm"
    jni_files = [p for p in (jni_src / "src").rglob("*.cpp") if not any(x in posix(p) for x in ("fake-jni", "baron", "/tests/", "/examples/"))]
    compile_batch(jni_files, jni_src, OBJ_DIR / "jnivm", j_flags, env)

    nat_dir = ROOT / "native"
    nat_files = [nat_dir / f"{f}.cpp" for f in NATIVE_FILES] + list((nat_dir / "jnivm_logger").glob("*.cpp"))
    compile_batch(nat_files, nat_dir, OBJ_DIR / "native", j_flags, env, force=True)

    flag_hdr = OBJ_DIR / "flag_names_path.h"
    flag_hdr.write_text(f'#define FLAG_NAMES_FILE "{posix(SW / "native-flag-names.txt")}"\n', encoding="utf-8")
    compile_batch(
        list(src_dir.glob("*.cpp")), src_dir, OBJ_DIR / f"port{emu_suf}",
        j_flags + emu_def + [f"-I{posix(src_dir)}", "-include", posix(flag_hdr)],
        env, force=True,
    )

    say(f"  [link] {out_name}.elf")
    zig = str(Path(zig_dir) / ("zig.exe" if (Path(zig_dir) / "zig.exe").exists() else "zig"))
    port_objs = [posix(p) for p in sorted((OBJ_DIR / f"port{emu_suf}").glob("*.o"))]
    extra_objs = [posix(p) for p in sorted((OBJ_DIR / "native").glob("*.o"))] + [posix(p) for p in sorted((OBJ_DIR / "jnivm").glob("*.o"))]
    elf = WORK / f"{out_name}.elf"
    run([
        zig, "ld.lld", "-m", "aarch64elf", "-T", posix(HERE / "switch.ld"),
        "-pie", "--no-dynamic-linker", "--gc-sections", "-z", "text", "-z", "now", "--eh-frame-hdr",
        "-Map", posix(WORK / f"{out_name}.elf.map"),
        posix(OBJ_DIR / "crt.o"), *port_objs, *extra_objs,
        "--start-group",
        posix(WORK / "mesa-out" / "lib" / "libEGL.a"),
        posix(WORK / "mesa-out" / "lib" / "libGLESv2.a"),
        posix(WORK / "mesa-out" / "lib" / "libglapi.a"),
        posix(LIB_DIR / "libdrm_nouveau.a"),
        posix(LIB_DIR / "libcxx.a"),
        posix(LIB_DIR / "libnx.a"),
        posix(LIB_DIR / "librt.a"),
        posix(SYSROOT / "lib" / "libsysbase.a"),
        posix(SYSROOT / "lib" / "libc.a"),
        posix(SYSROOT / "lib" / "libm.a"),
        posix(SYSROOT / "lib" / "libpthread.a"),
        "--end-group", "-o", posix(elf),
    ], env=env)

    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip() if (ROOT / "VERSION").exists() else "0.1.0"
    nacp = WORK / "witchbrew.nacp"
    nro = WORK / f"{out_name}.nro"
    say(f"  [nro] {nro.name}")
    run([str(WRAP / "nacptool"), "--create", "Witchbrew", "witchbrew", version, str(nacp)], env=env)
    run([str(WRAP / "elf2nro"), str(elf), str(nro), f"--nacp={nacp}"], env=env)
    say(f"  [ok] {nro} ({nro.stat().st_size / (1024 * 1024):.2f} MiB)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Standalone Witchbrew builder for Nintendo Switch.")
    ap.add_argument("--emulator", action="store_true", help="Build witchbrew-emulator.nro for Eden")
    ap.add_argument("--clean", action="store_true", help="Remove switch/build before starting")
    ap.add_argument("stages", nargs="*", help=f"Stages (default: all): {', '.join(ALL_STAGES)}")
    args = ap.parse_args()

    stages = args.stages or list(ALL_STAGES)
    for s in stages:
        if s not in ALL_STAGES:
            say(f"unknown stage '{s}'. Valid: {', '.join(ALL_STAGES)}")
            return 2

    say(f"environment: {os.environ.get('MSYSTEM', platform.system())} ({'MSYS2/Windows' if is_win() else 'POSIX'})")
    say(f"mode: {'emulator' if args.emulator else 'console'}")
    say(f"stages: {', '.join(stages)}")
    say(f"work dir: {WORK}")

    if args.clean and WORK.exists():
        say("cleaning work dir...")
        shutil.rmtree(WORK)
    for d in (WRAP, LIB_DIR, OBJ_DIR, PC_DIR, LOG_DIR):
        d.mkdir(parents=True, exist_ok=True)

    zig_dir = find_zig_dir()
    env = base_env(zig_dir)
    t_all = time.monotonic()
    for i, s in enumerate(stages, 1):
        t0 = time.monotonic()
        say(f"[{i}/{len(stages)}] {s}")
        if s == "tools":
            stage_tools(env)
        elif s == "newlib":
            stage_newlib(env)
        elif s == "runtime":
            stage_runtime(env, zig_dir)
        elif s == "mesa":
            stage_mesa(env)
        elif s == "port":
            stage_port(env, zig_dir, args.emulator)
        say(f"[{i}/{len(stages)}] {s} finished in {time.monotonic() - t0:.1f}s")

    say(f"all done in {time.monotonic() - t_all:.1f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
