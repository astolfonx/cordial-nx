# Cauldron

Minimal C++20 Nintendo Switch runtime/emulator skeleton built **only** for **Witchbrew**.

- **Graphics:** separate 1280×720 window (SDL2 when available).
- **Console:** terminal stdout/stderr (`[cauldron]` and `[guest]` prefixes).

> **Status:** Early foundation. Currently parses/validates `witchbrew.nro` (`NRO0` header and segments) and opens the separate SDL2 graphics window with a terminal console. AArch64 CPU execution (e.g. Dynarmic/Unicorn), Horizon SVCs, and Witchbrew-specific `nvdrv`/EGL bridging are not implemented yet.

## Build

```bash
cmake -S cauldron -B cauldron/build
cmake --build cauldron/build
```

On MSYS2 UCRT64, install SDL2 for the graphics window:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-SDL2
```

## Run

```bash
./cauldron/build/cauldron switch/build/witchbrew-emulator.nro
```

Or without opening a window:

```bash
./cauldron/build/cauldron switch/build/witchbrew-emulator.nro --headless
```
