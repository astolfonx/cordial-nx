> **Owner of Witchbrew is** [@LimesKey](https://github.com/LimesKey).

<p align="center">
  <img src="https://raw.githubusercontent.com/luohoa97/witchbrew/main/packaging/banner.svg" alt="Witchbrew" width="460">
</p>


# Witchbrew

**Witchbrew** is a native homebrew compatibility layer and runtime port of Witchbrew for the Nintendo Switch (Horizon OS). It loads and runs the official arm64-v8a Android Roblox client directly on Horizon OS — without Linux, Android, or Waydroid — using a custom ELF64 loader, lazy virtual memory management, Bionic/NDK translation, and hardware-accelerated Mesa 20.1 (nouveau).

> [!WARNING]
> **Experimental Software:** This port is under active development. Do not use your primary Roblox account, and always run on emuMMC with DNS MITM / Exosphere configured.

---

## Key Features

- **Native Execution on Horizon OS** — Directly loads `libroblox.so` (arm64-v8a) into process code memory with support for standard Android relocations and packed RELR/APS2 tables.
- **Zero-Dependency Self-Contained Toolchain** — Builds newlib, libnx, libc++, libc++abi, libunwind, libjnivm, libdrm_nouveau, and Mesa 20.1 (EGL / GLESv2) from scratch via ziglang — no pre-installed devkitPro required.
- **Lazy Virtual Memory & Exception Handling** — Implements `mmap`/`mprotect` backed on first access, up to 1 MB at a time, via Data Abort traps, preserving strict W^X kernel policies.
- **Hardware 3D Rendering & Audio** — Connects `ANativeWindow` to `NWindow` via Mesa's Gallium nouveau driver for Tegra X1, with audio routed through `audout`.
- **Full Joy-Con & Touch Support** — Maps Switch controllers (sticks, triggers, D-pad, face buttons) and handheld touchscreen events directly to Roblox's native input callbacks.
- **Automated SD Card Preparation** — Includes `switch/prepare.py` to unpack `.apk`, split APKs, or `.xapk` archives, extract SSL certificates, and fetch client settings automatically.

---

## Prerequisites

- **Console:** A modded Nintendo Switch running Atmosphère (emuMMC strongly recommended).
- **Game Title for Takeover:** Any installed game or cartridge (needed to launch Homebrew Menu with full ~3.2–3.5 GB RAM).
- **Roblox Client Files:** Your own arm64-v8a Roblox `.apk` (with `split_config.arm64_v8a.apk`) or `.xapk` pulled from an Android device.
- **Build Host:** An x86-64 Linux environment (native Linux, VM, or WSL2) with ~3–4 GB of free disk space.

---

## Building from Source

### 1. Install build dependencies

**Arch Linux:**
```bash
sudo pacman -S --needed base-devel git curl python python-zstandard zstd
```

**Debian / Ubuntu / WSL2:**
```bash
sudo apt update && sudo apt install -y build-essential git curl python3 python3-venv python3-pip zstd
pip install zstandard
```

### 2. Clone the repository and run the build script

```bash
git clone https://github.com/astolfonx/witchbrew
cd witchbrew
./switch/toolchain/build.sh
```

The first build compiles the entire cross-toolchain, libnx, libc++, and Mesa 20.1 (~10 minutes on 4 cores), runs the Unicorn kernel test suite, and outputs `switch/build/witchbrew.nro`.

---

## Preparing the SD Card

1. Place your Roblox `base.apk` + `split_config.arm64_v8a.apk` (or single `roblox.xapk`) inside the `witchbrew` directory.
2. Run the preparation script:

```bash
mkdir -p card
python3 switch/prepare.py --sd card --nro switch/build/witchbrew.nro roblox.xapk
```

*(If you use split APKs instead of an `.xapk`, pass `base.apk split_config.arm64_v8a.apk` at the end).*

3. Copy the generated `card/switch/` folder to the root of your Switch SD card (`sdmc:/`), merging it with the existing `switch` directory.

---

## Launching on Switch

1. Boot into Atmosphère with an active internet connection.
2. Hold **R** while launching any installed game or cartridge until the Homebrew Menu opens.
   > **Important:** Do not launch from the Album (Applet Mode). Witchbrew requires Title Takeover memory (~3.28 GB) to load the engine.
3. Select **Witchbrew** from the Homebrew Menu.

---

## Emulator (Eden)

Eden cannot open the Homebrew Menu, so there is a separate build that it starts directly, without title takeover:

```bash
./switch/toolchain/build.sh --emulator
python3 switch/prepare.py --sd ~/.local/share/eden/sdmc --nro switch/build/witchbrew-emulator.nro roblox.xapk
```

Then open `sdmc/switch/witchbrew/witchbrew.nro` in Eden. On Windows the card is `%APPDATA%\eden\sdmc`; [docs/switch.md](docs/switch.md#emulator) has the steps.

> [!WARNING]
> In Eden v0.2.1 it has loaded `libroblox.so` and then stopped on a memory limit. That is fixed under a test model of Eden's kernel, but not yet confirmed in Eden. Expect Eden to close about a minute after joining a game: it aborts on the raw `svc #0` calls described under Known Limitations.

---

## Controls

| Nintendo Switch | Roblox Action |
|---|---|
| Left / Right Sticks | Movement & Camera |
| D-Pad, L, R, ZL, ZR, +, − | Standard Gamepad Controls |
| B (Bottom) | Confirm / Jump (Button A layout) |
| A (Right) | Back / Cancel (Button B layout) |
| Y / X | Button X / Button Y |
| Touchscreen | Direct Touch Input (Handheld Mode) |

Selecting any text field automatically invokes the Horizon OS software keyboard.

---

## Architecture Overview

| Component | Description |
|---|---|
| `switch/source/elf_load.c` | Custom ARM64 ELF loader, RELR/APS2 relocator, and symbol resolver |
| `switch/source/vmem.c` | Virtual address reservation and demand-paged allocator, up to 1 MB at a time |
| `switch/source/exception.c` | Hardware exception trampoline for page faults, raw `svc #0` traps, and crash dumps |
| `switch/source/guest_*.c` | Threading (TPIDR_EL0 Bionic TLS isolation), epoll/timers, and POSIX syscalls |
| `switch/source/sockets.c` | BSD socket translation layer for HTTPS and RakNet UDP traffic |
| `switch/source/android.c` | Android NDK (`AAssetManager`, `ALooper`, `ANativeWindow`, EGL/GLESv2) |
| `switch/source/jni_vm.cpp` | JavaVM / JNIEnv bridge powered by libjnivm |
| `switch/source/start.cpp` | Engine bootstrap sequence (AppBridge, GameActivity) and HID gamepad polling |
| `switch/tests/horizon.py` | Unicorn-based Horizon OS kernel model used for automated CI verification |

---

## Known Limitations & Troubleshooting

- **Stock Kernel `svc #0` Behavior:** Roblox occasionally executes raw `svc #0` instructions directly. Stock Atmosphère clears register x8 on unknown SVCs, which may cause disconnects after ~1 minute in-game. An experimental kernel patch (`switch/kernel/keep-x8.patch`) is provided for advanced users building custom Mesosphere binaries.
- **No Media Codecs or WebView:** Video playback (`AMediaCodec`), voice chat, and embedded web views (such as interactive login captchas) are unsupported.
- **Logs & Security:** Every launch writes a fresh diagnostic log to `sdmc:/switch/witchbrew/witchbrew.log`. Never share the `sdmc:/switch/witchbrew/data/secure/` folder — it stores your session cookies in plaintext.

---

## License & Acknowledgments

- Built on top of Witchbrew, libnx, Mesa 20.1 (nouveau), libjnivm, and Zig/LLVM.
- Kernel patch files under `switch/kernel/` are licensed under GPL-2.0 in accordance with Atmosphère's libmesosphere.
