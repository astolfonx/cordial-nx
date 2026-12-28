#!/usr/bin/env python3
"""Witchbrew build runner with clean custom progress logs."""

import argparse
import os
import platform
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD_SH = ROOT / "switch" / "toolchain" / "build.sh"
WORK = Path(os.environ.get("WORK", ROOT / "switch" / "build"))
LOG_DIR = WORK / "log"
ALL_STAGES = ["tools", "newlib", "runtime", "mesa", "port", "check"]


def is_msys() -> bool:
    s = platform.system().lower()
    return any(x in s for x in ("mingw", "msys", "cygwin")) or bool(os.environ.get("MSYSTEM"))


def say(msg: str) -> None:
    print(f"[witchbrew] {msg}", flush=True)


def run_stage(stage: str, emulator: bool, idx: int, total: int) -> None:
    LOG_DIR.mkdir(parents=True, exist_ok=True)
    log_file = LOG_DIR / f"witchbrew-{stage}.log"
    cmd = ["bash", str(BUILD_SH)]
    if emulator:
        cmd.append("--emulator")
    cmd.append(stage)

    t0 = time.monotonic()
    say(f"[{idx}/{total}] stage '{stage}' starting...")

    with log_file.open("w", encoding="utf-8", errors="replace") as lf:
        proc = subprocess.Popen(
            cmd,
            cwd=ROOT,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
        )
        assert proc.stdout is not None
        for line in proc.stdout:
            lf.write(line)
            if line.startswith("FAILED ") or "error:" in line.lower() or "ERROR:" in line:
                say(f"  ! {line.rstrip()}")
        rc = proc.wait()

    dt = time.monotonic() - t0
    if rc != 0:
        say(f"[{idx}/{total}] stage '{stage}' FAILED (exit {rc}, {dt:.1f}s)")
        say(f"  last lines from {log_file}:")
        tail = log_file.read_text(encoding="utf-8", errors="replace").splitlines()[-20:]
        for line in tail:
            print(f"    {line}", file=sys.stderr)
        sys.exit(rc)

    say(f"[{idx}/{total}] stage '{stage}' done in {dt:.1f}s")


def main() -> int:
    ap = argparse.ArgumentParser(description="Build Witchbrew for Nintendo Switch.")
    ap.add_argument("--emulator", action="store_true", help="Build witchbrew-emulator.nro for Eden")
    ap.add_argument("--clean", action="store_true", help="Remove switch/build before starting")
    ap.add_argument("stages", nargs="*", help=f"Stages to run (default: all except check): {', '.join(ALL_STAGES)}")
    args = ap.parse_args()

    stages = args.stages or ["tools", "newlib", "runtime", "mesa", "port"]
    for s in stages:
        if s not in ALL_STAGES:
            say(f"unknown stage '{s}'. Valid: {', '.join(ALL_STAGES)}")
            return 2

    env_name = os.environ.get("MSYSTEM", platform.system())
    say(f"environment: {env_name} ({'MSYS2/Windows' if is_msys() else 'POSIX'})")
    say(f"mode: {'emulator (witchbrew-emulator.nro)' if args.emulator else 'console (witchbrew.nro)'}")
    say(f"stages: {', '.join(stages)}")
    say(f"work dir: {WORK}")

    if args.clean and WORK.exists():
        say("cleaning work dir...")
        shutil.rmtree(WORK)

    t_all = time.monotonic()
    for i, stage in enumerate(stages, 1):
        run_stage(stage, args.emulator, i, len(stages))

    out_name = "witchbrew-emulator.nro" if args.emulator else "witchbrew.nro"
    out_path = WORK / out_name
    if out_path.exists():
        size_mb = out_path.stat().st_size / (1024 * 1024)
        say(f"artifact ready: {out_path} ({size_mb:.2f} MiB)")
    say(f"all done in {time.monotonic() - t_all:.1f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
