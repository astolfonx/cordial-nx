# Nintendo Switch

<!-- description: The homebrew port of Cordial for a modded Nintendo Switch: what it needs, how to build and install it, and what has and has not been run. -->
<!-- icon: gamepad -->

`switch/` builds `cordial.nro`, a homebrew program that loads the arm64 Android
engine on Horizon, the Switch's own system, without Linux or Android.

> **It has never been run on a Switch, and never with Roblox's engine.** It
> builds, and its loader, memory, threads, system calls, Java side and saved
> session pass their tests under a model of Horizon's kernel that this
> repository wrote itself. Graphics, sound, network, controls and the start-up
> after `JNI_OnLoad` have only been compiled. Expect the first launch to stop
> somewhere; the log says where.

## What you need

- A Switch that already runs Atmosphere. Use emuMMC, and an account you can
  afford to lose: this is an unofficial client on a modified console.
- An installed game, or a cartridge. Cordial needs the memory a game gets.
- Your own Roblox APK, **arm64-v8a**, with its splits. Cordial contains no part
  of Roblox and does not fetch one.
- About 1 GB free on the SD card (INFERRED).
- x86-64 Linux with about 2 GB of disk to build on. devkitPro is not needed. It
  has been built on Debian 12 only; Windows through WSL is INFERRED.

## 1. Get a Linux terminal

On Linux, open one. On Windows, run this in PowerShell as administrator, restart
when asked, then open **Ubuntu 22.04** from the Start menu:

    wsl --install -d Ubuntu-22.04

Work in the Linux home folder, not under `/mnt/c`, and in a path without spaces.

## 2. Build it

    sudo apt update
    sudo apt install git build-essential python3 python3-venv zstd
    git clone https://github.com/astolfonx/cordial-nx
    cd cordial-nx
    switch/toolchain/build.sh

This downloads and compiles the C library, libnx and Mesa as well, which took
10 minutes on two cores. It ends with tests; the result is
`switch/build/cordial.nro`. After a failure run it again: it goes on from where
it was.

## 3. Get Roblox's APK

From an Android phone with Roblox installed, USB debugging on, and
[adb](https://developer.android.com/tools/releases/platform-tools):

    adb shell pm path com.roblox.client

Copy `base.apk` and `split_config.arm64_v8a.apk` from the paths it prints, with
`adb pull PATH` for each, leaving out the `package:` in front. A phone that lists
no `arm64_v8a` split has either one whole APK, which will do if it holds that
build, or a 32-bit build, which will not. `prepare.py` says which.

An `.xapk`, `.apkm` or `.apks` works too. `prepare.py` does not check who signed
it, so take it from somewhere you trust.

## 4. Fill the SD card

Put the APKs in `cordial-nx`. In WSL, `explorer.exe .` opens that folder in
Windows. Then:

    mkdir -p card
    switch/prepare.py --sd card --nro switch/build/cordial.nro base.apk split_config.arm64_v8a.apk

It ends with `ready: card/switch/cordial`. Copy the `switch` folder from `card`
to the root of the SD card, merging it with the one there. If the card is mounted
in Linux, name it after `--sd` instead and skip the copying.

The card should then hold:

    switch/cordial/cordial.nro
    switch/cordial/client-settings.json
    switch/cordial/engine-version
    switch/cordial/lib/libroblox.so
    switch/cordial/assets/...

`client-settings.json` is Roblox's public settings document, downloaded by
`prepare.py`. If that fails, open the address it prints in a browser and pass the
file with `--settings FILE`.

## 5. Start it

1. Put the card back and start Atmosphere, connected to the internet.
2. Hold **R** and start a game. Keep holding until the homebrew menu appears. It
   must not say "Applet Mode"; opened from the Album, Cordial has too little
   memory.
3. Open Cordial.

## Updating

    git pull
    switch/toolchain/build.sh port
    switch/prepare.py --sd card --settings-only --nro switch/build/cordial.nro

Copy the folder to the card again. The last command also refreshes the settings,
which Roblox changes often. For a new Roblox version, repeat steps 3 and 4.

## When it stops

Everything is in `switch/cordial/cordial.log` on the card, begun afresh at each
start: copy it before trying again, and attach it to a report. A
crash is reported there with its registers and a backtrace as offsets into
`libroblox.so`. Check a log before sharing it: Cordial writes no cookie or name
to it, but the engine's own messages are not filtered.

**The session is stored in the clear**, in `switch/cordial/data/secure/`: Horizon
gives homebrew no keyring. Anyone holding the card can use your account. Signing
out removes it.

## Controls

| Switch | Roblox |
|---|---|
| Sticks, D-pad, L, R, ZL, ZR, +, − | the same on an Xbox pad |
| B (bottom) | A, confirm |
| A (right) | B |
| Y / X | X / Y |
| Touch screen | touch, in handheld mode |

Choosing a text box opens the system keyboard.

## Known limits

- **A joined game may end after about a minute** on a stock kernel. The engine
  makes a few system calls without libc, and Atmosphere's kernel erases the
  number of each before Cordial sees it.
  [`switch/kernel/`](../switch/kernel/README.md) has the detail and a kernel
  patch that has not been booted.
- Memory cannot be writable and executable at once, so such a request is refused.
- No media codecs, voice chat, web view, IPv6 or battery level.
- C++ exceptions cannot cross from the engine into Cordial's own code.
- The post-start step waits a fixed 250 ms where the desktop client watches the
  engine's log.

## How it is put together

| File in `switch/source/` | Part |
|---|---|
| `elf_load.c` | Loads the engine as process code memory, relocates it, answers its imports |
| `vmem.c` | `mmap` and `mprotect` with real protection, in 64 KB granules backed on first touch |
| `exception.c` | Page faults, the engine's raw system calls, crash reports |
| `guest_thread.c`, `guest_syscall.c`, `guest_fd.c`, `sockets.c` | Android's threads, system calls, epoll and friends, sockets |
| `files.c` | Android paths on the card, `/proc`, `/sys`, `/dev/urandom` |
| `imports.c`, `android.c`, `media.c` | Android's C library and NDK |
| `jni_vm.cpp`, `host.cpp`, `session.cpp` | What Cordial's own Java side (`native/`) expects around it |
| `start.cpp` | The start-up order of `crates/cordial-runtime/src/bin/load/`, then input |
| `audio.cpp` | OpenSL ES (`native/opensles.cpp`) over audout |

Graphics are devkitPro's Mesa 20.1 (nouveau, OpenGL ES), linked in. The engine's
code is not modified (ADR-001, ADR-003).

`switch/toolchain/build.sh check` runs the tests. `switch/tests/engine.c` plays
the engine; `switch/tests/horizon.py` is the kernel, on Unicorn. The model was
written from reading Atmosphere's source, so a wrong reading there would pass here.
