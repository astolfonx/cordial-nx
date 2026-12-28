# Nintendo Switch

<!-- description: The homebrew port of Witchbrew for a modded Nintendo Switch: what it needs, how to build and install it, and what has and has not been run. -->
<!-- icon: gamepad -->

`switch/` builds `witchbrew.nro`, a homebrew program that loads the arm64 Android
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
- An installed game, or a cartridge. Witchbrew needs the memory a game gets.
- Your own Roblox APK, **arm64-v8a**, with its splits. Witchbrew contains no part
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
    git clone https://github.com/astolfonx/witchbrew
    cd witchbrew
    switch/toolchain/build.sh

This downloads and compiles the C library, libnx and Mesa as well, which took
10 minutes on two cores. It ends with tests; the result is
`switch/build/witchbrew.nro`. After a failure run it again: it goes on from where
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

Put the APKs in `witchbrew`. In WSL, `explorer.exe .` opens that folder in
Windows. Then:

    mkdir -p card
    switch/prepare.py --sd card --nro switch/build/witchbrew.nro base.apk split_config.arm64_v8a.apk

It ends with `ready: card/switch/witchbrew`. Copy the `switch` folder from `card`
to the root of the SD card, merging it with the one there. If the card is mounted
in Linux, name it after `--sd` instead and skip the copying.

The card should then hold:

    switch/witchbrew/witchbrew.nro
    switch/witchbrew/client-settings.json
    switch/witchbrew/engine-version
    switch/witchbrew/lib/libroblox.so
    switch/witchbrew/assets/...

`client-settings.json` is Roblox's public settings document, downloaded by
`prepare.py`. If that fails, open the address it prints in a browser and pass the
file with `--settings FILE`.

## 5. Start it

1. Put the card back and start Atmosphere, connected to the internet.
2. Hold **R** and start a game. Keep holding until the homebrew menu appears. It
   must not say "Applet Mode"; opened from the Album, Witchbrew has too little
   memory.
3. Open Witchbrew.

## Updating

    git pull
    switch/toolchain/build.sh port
    switch/prepare.py --sd card --settings-only --nro switch/build/witchbrew.nro

Copy the folder to the card again. The last command also refreshes the settings,
which Roblox changes often. For a new Roblox version, repeat steps 3 and 4.

## When it stops

Everything is in `switch/witchbrew/witchbrew.log` on the card, begun afresh at each
start: copy it before trying again, and attach it to a report. A
crash is reported there with its registers and a backtrace as offsets into
`libroblox.so`. Check a log before sharing it: Witchbrew writes no cookie or name
to it, but the engine's own messages are not filtered.

**The session is stored in the clear**, in `switch/witchbrew/data/secure/`: Horizon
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

## Emulator

An emulator starts Witchbrew directly: no homebrew menu, no game to hold R over. It
needs its own build, because it gives the program no process handle and does not
tell it about page faults, and the console build depends on both.

> **In Eden v0.2.1 it loads `libroblox.so`, starts its code, and then stopped for
> want of memory** (seen on 2026-12-23, `photo/eden.png`). The cause, the kernel's
> limit on separate mappings, is dealt with since; that build has only passed the
> tests under a model of [Eden's](https://git.eden-emu.dev/eden-emu/eden) kernel.
> Nothing past that point has been seen to work. **Expect Eden itself to close about a minute after you
> join a game**: the engine makes a few system calls without libc, and Eden's
> x86-64 CPU core aborts on the first. Witchbrew does not change the engine's code,
> so only a change to Eden can cure that. Others descended from yuzu should
> behave alike (INFERRED).

1. Build it. `witchbrew.nro` for the console is a separate file and stays as it was:

        switch/toolchain/build.sh --emulator

   After a console build, `switch/toolchain/build.sh --emulator port` is enough.
2. Get the APK as in step 3 above.
3. Find Eden's data folder: `~/.local/share/eden` on Linux, `%APPDATA%\eden` on
   Windows, or `user` next to the program if that exists. The `sdmc` folder in it
   is the SD card.
4. Fill that card. On Linux, straight into it:

        switch/prepare.py --sd ~/.local/share/eden/sdmc --nro switch/build/witchbrew-emulator.nro base.apk split_config.arm64_v8a.apk

   From WSL, use `--sd card` as in step 4 above and copy `card/switch` into
   `sdmc`. Either way the program ends up as `sdmc/switch/witchbrew/witchbrew.nro`.
5. In Eden, open that `witchbrew.nro` as a file, or add `sdmc/switch/witchbrew` as a
   game folder and start it from the list. Leave program arguments empty.

The log is `sdmc/switch/witchbrew/witchbrew.log`. A crash leaves no report in it, as
Eden does not hand one to the program; send Eden's own log as well.

What differs from the console: memory is taken when the engine maps it rather
than when it touches it, so more is used, and `MADV_DONTNEED` clears memory
without giving it back; datagrams go one at a time; peeking at a socket is
refused.

A log line `vmem: cannot back ...: 0xce01` means the kernel ran out of records of
mappings, not that memory ran out.

## Known limits

- **A joined game may end after about a minute** on a stock kernel. The engine
  makes a few system calls without libc, and Atmosphere's kernel erases the
  number of each before Witchbrew sees it.
  [`switch/kernel/`](../switch/kernel/README.md) has the detail and a kernel
  patch that has not been booted.
- Memory cannot be writable and executable at once, so such a request is refused.
- No media codecs, voice chat, web view, IPv6 or battery level.
- C++ exceptions cannot cross from the engine into Witchbrew's own code.
- The post-start step waits a fixed 250 ms where the desktop client watches the
  engine's log.

## How it is put together

| File in `switch/source/` | Part |
|---|---|
| `elf_load.c` | Loads the engine as process code memory, relocates it, answers its imports |
| `vmem.c` | `mmap` and `mprotect` with real protection, backed on first touch, up to 1 MB at a time |
| `exception.c` | Page faults, the engine's raw system calls, crash reports |
| `guest_thread.c`, `guest_syscall.c`, `guest_fd.c`, `sockets.c` | Android's threads, system calls, epoll and friends, sockets |
| `files.c` | Android paths on the card, `/proc`, `/sys`, `/dev/urandom` |
| `imports.c`, `android.c`, `media.c` | Android's C library and NDK |
| `jni_vm.cpp`, `host.cpp`, `session.cpp` | What Witchbrew's own Java side (`native/`) expects around it |
| `start.cpp` | The start-up order of `crates/witchbrew-runtime/src/bin/load/`, then input |
| `audio.cpp` | OpenSL ES (`native/opensles.cpp`) over audout |

Graphics are devkitPro's Mesa 20.1 (nouveau, OpenGL ES), linked in. The engine's
code is not modified (ADR-001, ADR-003).

`switch/toolchain/build.sh check` runs the tests, and with `--emulator` those of
the emulator build. `switch/tests/engine.c` plays
the engine; `switch/tests/horizon.py` is the kernel, on Unicorn. The model was
written from reading Atmosphere's source, and Eden's for `--emulator`, so a wrong
reading there would pass here.
