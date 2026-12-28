# Witchbrew

Witchbrew is a Nintendo Switch homebrew port that loads the Android ARM64 Roblox engine (`libroblox.so`) directly on Horizon OS without emulation or devkitPro.

> **Status:** Experimental / work in progress.
>
> - **In Eden v0.2.1:** `libroblox.so` (engine `2.750.0.2046`) loads, relocates 604,933 entries with 0 unanswered imports, runs 2,376 constructors, passes `JNI_OnLoad`, completes `configure()` and all `lifecycle_callbacks()` through `nativeOnPostResumed ok`. Beyond that point, Eden itself stops inside `dynarmic` (an unimplemented `MRS` instruction) and later in `Service.NVDRV`.
> - **On real Nintendo Switch hardware:** Not yet tested.

## Requirements

- Your own Roblox Android APK / XAPK / split APKs containing `lib/arm64-v8a/libroblox.so` (not included in this repository).
- Either:
  - **Linux:** `git`, `make`, `gcc`, `python3` (with `venv`).
  - **Windows (MSYS2 UCRT64):** `git`, `make`, `gcc`, `flex`, `bison`, `m4`, `patch`, `diffutils`, `mingw-w64-ucrt-x86_64-zig`, `mingw-w64-ucrt-x86_64-python`, `mingw-w64-ucrt-x86_64-meson`, `mingw-w64-ucrt-x86_64-python-mako`, `mingw-w64-ucrt-x86_64-python-setuptools`.

No devkitPro installation is required: `switch/toolchain/build.sh` builds a self-contained toolchain using Zig's clang/lld, newlib, libnx, libc++, and Mesa from source.

## Building

### Console build (Atmosphere + hbmenu)

```bash
./switch/toolchain/build.sh
```

Output: `switch/build/witchbrew.nro`.

### Emulator build (Eden)

Emulators start NROs directly without hbmenu title takeover and do not deliver data-abort exceptions to user code. Use `--emulator` to build a variant that backs memory eagerly on `mmap`/`mprotect`:

```bash
./switch/toolchain/build.sh --emulator
```

Output: `switch/build/witchbrew-emulator.nro`.

To rebuild only the port after the toolchain is built:

```bash
./switch/toolchain/build.sh [--emulator] port
```

### MSYS2 UCRT64 notes

Install dependencies first:

```bash
pacman -S --needed git make gcc flex bison m4 patch diffutils \
  mingw-w64-ucrt-x86_64-zig mingw-w64-ucrt-x86_64-python \
  mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-python-mako \
  mingw-w64-ucrt-x86_64-python-setuptools
```

## Preparing the SD card

Use `switch/prepare.py` with your own APK/XAPK:

```bash
python3 switch/prepare.py --sd card --nro switch/build/witchbrew-emulator.nro path/to/roblox.xapk
```

Copy the contents of `card/` to your Switch SD card (or Eden's `sdmc/` directory).

- On a **console**, open hbmenu in **full-memory mode** (hold **R** while launching a game; applet mode from the Album does not have enough memory) and launch `witchbrew.nro`.
- In **Eden**, add `sdmc/switch/witchbrew` as a game directory and launch `witchbrew.nro`.

Logs are written to `sdmc:/switch/witchbrew/witchbrew.log`.

## Repository layout

| Path | Description |
| --- | --- |
| `switch/source/` | Horizon OS host layer: loader, virtual memory (`vmem.c`), threads, syscalls, sockets, audio, JNI startup, Android stubs |
| `switch/toolchain/` | Self-contained Zig/clang/newlib/libnx/Mesa build script and wrappers |
| `switch/tests/` | Kernel model (`horizon.py`) and engine relocation/memory test suite |
| `switch/prepare.py` | Extracts your APK/XAPK into the `sdmc:/switch/witchbrew` layout |
| `switch/kernel/` | Optional Atmosphere patch for raw `svc #0` handling (`keep-x8.patch`) |
| `native/` | C++ JNI bridge (`libjnivm` bindings for Android/Roblox Java classes) |
| `third_party/` | Submodules (`libjnivm`, `mcpelauncher-linker`) |
| `patches/` | Minimal patch applied to the build copy of `libjnivm` |
| `docs/switch.md` | Detailed technical guide |

## What is not implemented

- Video decoding / MediaCodec / AImageReader (return honest failures)
- WebView, voice chat, battery reporting, IPv6

## License

GPL-3.0-or-later. See `LICENSE`, `NOTICE`, and `THIRD-PARTY-NOTICES.md`.
