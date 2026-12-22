# A kernel that keeps x8

`libroblox.so` has 16 `svc #0` instructions of its own: Linux system calls made
without libc, with the call's number in x8. On Horizon they are invalid system
calls, and Cordial's exception handler answers them (`../source/exception.c`).

Atmosphere's kernel overwrites x8 to x17 before it raises that exception, so the
handler sees the arguments and not the number. Cordial then answers `ENOSYS` and
logs, once:

    svc #0 at ... arrived without its number: this kernel erases x8. ENOSYS.

Cordial does not patch the engine's code to avoid this (ADR-001, ADR-003).

**What it costs.** On Linux, about a minute after joining a game, one engine
thread reads `/proc/self/maps` this way. When those calls were refused there,
the server ended the session with error 304. That the refusal caused it is
INFERRED. So on a stock kernel expect the menus to be reachable at best, and a
joined game to end after about a minute.

## The patch

GPL-2.0 only, as Atmosphere is.

`keep-x8.patch` is against Atmosphere 1.12.3 (`48d32d177`) and changes two
instructions in `SvcHandler64`: x8 is stored on entry, and the invalid-call path
no longer clears it. Valid system calls behave as before. x8 is the caller's own
value, so nothing of the kernel's is exposed.

It has been assembled, with clang. **It has never been built into a kernel or
booted.** A kernel that does not boot shows a black screen or a panic; taking
`mesosphere.bin` off the card undoes it. Try it on emuMMC.

    git clone --branch 1.12.3 https://github.com/Atmosphere-NX/Atmosphere
    cd Atmosphere
    git apply /path/to/cordial-nx/switch/kernel/keep-x8.patch
    make -C mesosphere           # devkitA64; see docs/building.md there

Copy the `mesosphere.bin` this makes to `atmosphere/mesosphere.bin` on the card.
fusee loads it in place of the built-in kernel when that file exists (read in
`fusee_stratosphere.cpp`, not tried). It has to match the Atmosphere version in
use: remove or rebuild it with every update.

`../tests/horizon.py --keep-x8` models this kernel, and the raw system calls
work there.
