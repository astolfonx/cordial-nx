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

- A Switch that runs Atmosphere. Use emuMMC, and an account you can afford to
  lose: this is an unofficial client on a modified console.
- Your own Roblox APK, **arm64-v8a**, with its splits. Cordial contains no part
  of Roblox and does not fetch one.
- About 1 GB free on the SD card (INFERRED).
- To build: x86-64 Linux with git, make, gcc, patch, python3 and its venv, and
  about 2 GB of disk. devkitPro is not needed.

## Build and install

    switch/toolchain/build.sh
    switch/prepare.py --sd /path/to/card --nro switch/build/cordial.nro base.apk split_config.arm64_v8a.apk

`prepare.py` also takes one `.xapk`, `.apkm` or `.apks`. It puts the engine, its
assets, its version and Roblox's public settings document in `switch/cordial/`
on the card. The document is compressed with zstd: Python before 3.14 needs
`pip install zstandard`, or the `zstd` program. Roblox changes the settings
often; `prepare.py --sd /path/to/card --settings-only` refreshes them.

Hold **R** while starting an installed game and open Cordial from the homebrew
menu that appears. Opened from the Album it has too little memory, and says so.

## When it stops

Everything is in `switch/cordial/cordial.log`, begun afresh at each start. A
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
