#!/usr/bin/env python3
"""Runs a Switch ELF on a small model of Horizon's kernel, under unicorn.

Only what the port leans on is modelled: memory states and the calls that change
them, threads, locks, and user-mode exceptions. The rules are Mesosphere's
(kern_k_page_table_base.cpp, kern_svc_*.cpp), read and rewritten here, so a pass
says that the port agrees with that reading, not that it runs on a console.
There are no services: svcConnectToNamedPort fails. SVC 0x7E, which no kernel
has, gives the test program files from --root.

    horizon.py test.elf --root DIR

--emulator is Eden's kernel instead (core/hle/kernel, core/arm, core/loader/nro.cpp),
where it differs: no homebrew environment, no exception ever delivered to the
program, and an emulator that aborts on `svc #0`. Either ends the run here.
"""
import argparse, ctypes, mmap, os, struct, sys, time
import lief
from unicorn import *
from unicorn.arm64_const import *

PAGE = 0x1000
FREE, CODE, CODEDATA, NORMAL, ALIAS_CODE, ALIAS_CODEDATA, STACK, TLS = 0, 3, 4, 5, 8, 9, 11, 12
R, W, X = 1, 2, 4
HEAP, HEAP_SIZE = 0x4000000000, 0x180000000
ALIAS, ALIAS_SIZE = 0x3000000000, 0x1000000000
STACKS, STACKS_SIZE = 0x2000000000, 0x80000000
ASLR, ASLR_SIZE = 0x8000000, 0x7FF8000000
IMAGE, TLS_AT, PLR = 0x7100000000, 0x7000000000, 0x7000200000
WAITERS = 0x40000000


def err(d): return (d << 9) | 1
BAD_SIZE, BAD_ADDR, BAD_STATE, BAD_PERM, BAD_REGION = err(101), err(102), err(106), err(108), err(110)
NO_BLOCKS = err(103)
BAD_HANDLE, TIMEOUT, NOT_FOUND, BAD_STATE2 = err(114), err(117), err(121), err(125)

GPR = [UC_ARM64_REG_X0 + i for i in range(29)] + [UC_ARM64_REG_X29, UC_ARM64_REG_X30]
SP, PC, PSTATE = UC_ARM64_REG_SP, UC_ARM64_REG_PC, UC_ARM64_REG_PSTATE


class Thread:
    def __init__(self, tid, handle):
        self.tid, self.handle, self.ctx = tid, handle, None
        self.state, self.wake, self.started = "new", None, False
        self.lock = self.key = self.addr = None
        self.tag = 0
        self.joins = None


class Exit(Exception):
    pass


class Machine:
    def __init__(self, elf, root, heap_mb, x8, emulator=False, blocks=20000):
        self.uc = uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.root, self.keep_x8, self.emulator = root, x8, emulator
        self.arena_size = (heap_mb << 20) + (64 << 20)
        self.arena = mmap.mmap(-1, self.arena_size)
        self.host = ctypes.addressof(ctypes.c_char.from_buffer(self.arena))
        self.top = 0
        self.heap_max = heap_mb << 20
        self.pages = {}  # va page -> [state, perm, host offset, locked]
        # KMemoryBlock: a run of alike pages. An alias and its source each start
        # one that never merges with what is before it (`heads`).
        self.heads, self.blocks, self.blocks_most, self.blocks_max = set(), 1, 1, blocks
        self.threads, self.now, self.files = [], None, {}
        self.event = None
        self.in_exc = False
        self.counts = {}
        self.next_handle = 0x100
        self.exit_code = None
        self.exceptions = 0
        uc.hook_add(UC_HOOK_INTR, self.on_intr)
        uc.hook_add(UC_HOOK_MEM_INVALID, self.on_mem)
        self.load(elf)

    # ---- memory
    def alloc(self, size):
        at = self.top
        self.top += size
        assert self.top <= self.arena_size
        return at

    def starts(self, a, b):
        """How many blocks start at pages [a, b)."""
        kind = lambda p: (p[0], p[1], p[3]) if p else None
        n, before = 0, kind(self.pages.get(a - 1))
        for q in range(a, b):
            k = kind(self.pages.get(q))
            n += k != before or q in self.heads
            before = k
        return n

    def put(self, va, n, state, perm, off, locked=False, head=False):
        p = va // PAGE
        was = self.starts(p, p + n + 1)
        self.put_pages(va, n, state, perm, off, locked)
        (self.heads.add if head else self.heads.discard)(p) if head is not None else None
        self.blocks += self.starts(p, p + n + 1) - was
        self.blocks_most = max(self.blocks_most, self.blocks)

    def put_pages(self, va, n, state, perm, off, locked):
        """n pages at va; `off` None keeps each page's backing."""
        run = None
        for i in range(n):
            p = va // PAGE + i
            old = self.pages.get(p)
            o = old[2] if off is None else off + i * PAGE
            self.pages[p] = [state, perm, o, locked]
            if old: 
                if run and run[2] and run[0] + run[1] == p * PAGE: run[1] += PAGE
                else:
                    if run: self.uc.mem_unmap(run[0], run[1])
                    run = [p * PAGE, PAGE, True]
        if run: self.uc.mem_unmap(run[0], run[1])
        # one host mapping per run that is contiguous in the arena
        i = 0
        while i < n:
            base = self.pages[va // PAGE + i][2]
            j = i + 1
            while j < n and self.pages[va // PAGE + j][2] == base + (j - i) * PAGE: j += 1
            prot = (UC_PROT_READ if perm & R else 0) | (UC_PROT_WRITE if perm & W else 0) | (UC_PROT_EXEC if perm & X else 0)
            self.uc.mem_map_ptr(va + i * PAGE, (j - i) * PAGE, prot, self.host + base)
            i = j

    def drop(self, va, n):
        p = va // PAGE
        was = self.starts(p, p + n + 1)
        for i in range(n): del self.pages[p + i]
        self.heads.discard(p)
        self.blocks += self.starts(p, p + n + 1) - was
        self.uc.mem_unmap(va, n * PAGE)

    def run(self, va, size):
        return [self.pages.get(p) for p in range(va // PAGE, (va + size) // PAGE)]

    def rd32(self, a): return struct.unpack("<I", self.uc.mem_read(a, 4))[0]
    def wr32(self, a, v): self.uc.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))

    def load(self, path):
        e = lief.parse(path)
        top = max(s.virtual_address + s.virtual_size for s in e.segments if s.type == lief.ELF.Segment.TYPE.LOAD)
        off = self.alloc((top + 0xFFFF) & ~0xFFFF)
        for s in e.segments:
            if s.type != lief.ELF.Segment.TYPE.LOAD: continue
            c = bytes(s.content)
            self.arena[off + s.virtual_address:off + s.virtual_address + len(c)] = c
            f = int(s.flags)
            size = (s.virtual_size + 0xFFF) & ~0xFFF
            self.put(IMAGE + s.virtual_address, size // PAGE, CODEDATA if f & 2 else CODE,
                     (R if f & 4 else 0) | (W if f & 2 else 0) | (X if f & 1 else 0), off + s.virtual_address)
        self.symbols = sorted((s.value, s.name) for s in e.symbols if s.value and s.name)
        self.heap_off = self.alloc(self.heap_max)
        self.put(PLR, 1, TLS, R | W, self.alloc(PAGE))
        self.put(TLS_AT, 256, TLS, R | W, self.alloc(256 * PAGE))
        stack = self.alloc(0x100000)
        self.put(STACKS, 0x100, STACK, R | W, stack)
        if self.emulator:
            t = self.thread(IMAGE, 0, STACKS + 0x100000)
            t.state = "ready"
            self.uc.context_restore(t.ctx)
            self.uc.reg_write(UC_ARM64_REG_X1, t.handle)
            t.ctx = self.uc.context_save()
            return
        # The homebrew ABI's environment block.
        env = [(1, 0, 0x100, 0), (6, 0, 2**64 - 1, 2**64 - 1), (10, 0, 0xFFFF8001, 0), (16, 0, 0x140000, 0x41544D4F53504852), (0, 0, 0, 0)]
        self.uc.mem_write(STACKS, b"".join(struct.pack("<IIQQ", *x) for x in env))
        t = self.thread(IMAGE, STACKS, STACKS + 0x100000)
        t.state = "ready"
        self.uc.context_restore(t.ctx)
        self.uc.reg_write(UC_ARM64_REG_X1, 2**64 - 1)
        t.ctx = self.uc.context_save()

    def name(self, a):
        import bisect
        if IMAGE <= a < IMAGE + 0x10000000:
            i = bisect.bisect(self.symbols, (a - IMAGE, "\xff")) - 1
            if i >= 0: return "%s+%#x" % (self.symbols[i][1], a - IMAGE - self.symbols[i][0])
        return "%#x" % a

    # ---- threads
    def thread(self, entry, arg, sp):
        t = Thread(len(self.threads) + 1, self.next_handle)
        self.next_handle += 1
        saved = self.uc.context_save()
        for r in GPR: self.uc.reg_write(r, 0)
        self.uc.reg_write(UC_ARM64_REG_X0, arg)
        self.uc.reg_write(SP, sp)
        self.uc.reg_write(PC, entry)
        self.uc.reg_write(UC_ARM64_REG_TPIDR_EL0, 0)
        tls = TLS_AT + 0x200 * len(self.threads)
        self.uc.mem_write(tls, bytes(0x200))
        self.uc.reg_write(UC_ARM64_REG_TPIDRRO_EL0, tls)
        t.tls = tls
        t.ctx = self.uc.context_save()
        self.uc.context_restore(saved)
        self.threads.append(t)
        return t

    def by_handle(self, h):
        if h == 0xFFFF8000: return self.now
        return next((t for t in self.threads if t.handle == h), None)

    def wait(self, state, timeout=-1):
        t = self.now
        t.state = state
        t.wake = None if timeout < 0 or timeout >= 2**63 else time.monotonic() + timeout / 1e9

    def ready(self, t, rc):
        t.state, t.wake, t.key, t.lock, t.addr = "ready", None, None, None, None
        t.rc = rc
        t.pending = True

    def take_lock(self, t, mutex, tag):
        """t is given the mutex, or queued for it: what the kernel does for a woken condvar waiter."""
        v = self.rd32(mutex)
        if v == 0:
            self.wr32(mutex, tag | (WAITERS if any(o.lock == mutex for o in self.threads if o is not t) else 0))
            self.ready(t, 0)
        else:
            self.wr32(mutex, v | WAITERS)
            t.state, t.wake, t.key, t.lock, t.tag = "lock", None, None, mutex, tag

    def unlock(self, mutex):
        w = [t for t in self.threads if t.lock == mutex and t.state == "lock"]
        if not w: return self.wr32(mutex, 0)
        self.wr32(mutex, w[0].tag | (WAITERS if len(w) > 1 else 0))
        self.ready(w[0], 0)

    # ---- running
    def on_intr(self, uc, no, _):
        self.event = ("intr", no)
        uc.emu_stop()

    def on_mem(self, uc, access, addr, size, value, _):
        self.event = ("mem", access, addr)
        return False

    def go(self, limit):
        end = time.monotonic() + limit
        last = 0
        while self.exit_code is None:
            if time.monotonic() > end:
                self.dump()
                raise SystemExit("horizon: still running after %d s" % limit)
            if not (self.in_exc and self.now):
                nowt = time.monotonic()
                for t in self.threads:
                    if t.wake is not None and t.wake <= nowt:
                        self.ready(t, 0 if t.state == "sleep" else TIMEOUT)
                n = len(self.threads)
                t = next((self.threads[(last + 1 + i) % n] for i in range(n) if self.threads[(last + 1 + i) % n].state == "ready"), None)
                if t is None:
                    if all(t.wake is None for t in self.threads):
                        self.dump()
                        raise SystemExit("horizon: every thread waits for another")
                    time.sleep(0.0005)
                    continue
                last = self.threads.index(t)
                self.now = t
                self.uc.context_restore(t.ctx)
                if getattr(t, "pending", False):
                    self.uc.reg_write(UC_ARM64_REG_X0, t.rc)
                    t.pending = False
            self.event = None
            pc = self.uc.reg_read(PC)
            try:
                self.uc.emu_start(pc, 0, timeout=0)
            except UcError as e:
                if not self.event or self.event[0] != "mem":
                    self.event = ("bad", str(e))
            self.handle()
            if self.now.state != "dead": self.now.ctx = self.uc.context_save()
        return self.exit_code

    def handle(self):
        ev = self.event
        if ev is None: return
        uc = self.uc
        pc = uc.reg_read(PC)
        if ev[0] == "intr" and ev[1] == 2:
            imm = (self.rd32(pc - 4) >> 5) & 0xFFFF
            self.counts[imm] = self.counts.get(imm, 0) + 1
            if self.in_exc and imm != 0x28: raise SystemExit("horizon: svc %#x while handling an exception" % imm)
            f = getattr(self, "svc_%02x" % imm, None)
            if f:
                f(*[uc.reg_read(GPR[i]) for i in range(6)])
            elif imm == 0:
                # The dispatcher returns to user mode through its error path with
                # x8-x17 already cleared.
                for i in range(8 if not self.keep_x8 else 9, 18): uc.reg_write(GPR[i], 0)
                self.exception(0x301, pc - 4, 0x56000000, 0)
            else: raise SystemExit("horizon: svc %#x is not modelled, from %s" % (imm, self.name(pc)))
        elif ev[0] == "mem":
            _, access, addr = ev
            if access in (UC_MEM_FETCH_UNMAPPED, UC_MEM_FETCH_PROT): self.exception(0x100, pc, 0x82000007, addr)
            else:
                write = access in (UC_MEM_WRITE_UNMAPPED, UC_MEM_WRITE_PROT)
                self.exception(0x101, pc, 0x92000007 | (0x40 if write else 0), addr)
        elif ev[0] == "intr" and ev[1] == 7: self.exception(0x106, pc, 0xF2000000 | (self.rd32(pc) >> 5 & 0xFFFF), 0)
        else:
            self.dump()
            raise SystemExit("horizon: %s at %s: %08x" % (ev, self.name(pc), self.rd32(pc)))

    def exception(self, kind, pc, esr, far):
        uc = self.uc
        if self.emulator:
            self.dump()
            raise SystemExit("horizon: exception %#x at %s, far %#x: %s" % (kind, self.name(pc), far,
                             "svc #0 aborts the emulator" if kind == 0x301 else "an emulator does not tell the program"))
        if self.in_exc:
            self.dump()
            raise SystemExit("horizon: exception %#x at %s, far %#x, inside an exception" % (kind, self.name(pc), far))
        self.exceptions += 1
        x = [uc.reg_read(GPR[i]) for i in range(9)]
        frame = struct.pack("<12QIIIIQ", *x, uc.reg_read(UC_ARM64_REG_X30), uc.reg_read(SP), pc,
                            uc.reg_read(PSTATE) & 0xFFFFFFFF, 0, 0, esr, far)
        uc.mem_write(PLR, frame)
        uc.reg_write(UC_ARM64_REG_X0, kind)
        uc.reg_write(UC_ARM64_REG_X1, PLR)
        uc.reg_write(SP, PLR + 0x1000)
        uc.reg_write(PC, IMAGE)
        self.in_exc = True

    def dump(self):
        for t in self.threads:
            if t.state == "dead": continue
            if t is self.now: r = self.uc
            else:
                self.uc.context_restore(t.ctx)
                r = self.uc
            print("  thread %d %s pc %s lr %s sp %#x lock %s key %s" % (t.tid, t.state, self.name(r.reg_read(PC)),
                  self.name(r.reg_read(UC_ARM64_REG_X30)), r.reg_read(SP), t.lock and hex(t.lock), t.key and hex(t.key)))

    def ret(self, rc, *out):
        self.uc.reg_write(UC_ARM64_REG_X0, rc)
        for i, v in enumerate(out): self.uc.reg_write(GPR[i + 1], v & (2**64 - 1))

    # ---- memory calls
    def svc_01(self, _, size, *__):
        if size & 0x1FFFFF: return self.ret(BAD_SIZE)
        if size > self.heap_max: return self.ret(err(104))
        self.put(HEAP, size // PAGE, NORMAL, R | W, self.heap_off)
        self.heap_now = size
        self.ret(0, HEAP)

    def svc_02(self, va, size, perm, *_):
        if perm not in (0, R, R | W): return self.ret(BAD_PERM)
        ps = self.run(va, size)
        if any(p is None or p[0] not in (CODEDATA, NORMAL, ALIAS_CODEDATA) or p[3] for p in ps) or len({(p[0], p[1]) for p in ps}) != 1: return self.ret(BAD_STATE)
        if self.blocks + 2 > self.blocks_max: return self.ret(NO_BLOCKS)
        self.put(va, size // PAGE, ps[0][0], perm, None, head=None)
        self.ret(0)

    def svc_03(self, va, size, mask, attr, *_):
        self.ret(0)  # uncached, or permission-locked: neither changes what runs here

    def svc_04(self, dst, src, size, *_):
        if not STACKS <= dst < STACKS + STACKS_SIZE: return self.ret(BAD_REGION)
        if any(self.run(dst, size)): return self.ret(BAD_STATE)
        ps = self.run(src, size)
        if any(p is None or p[0] not in (NORMAL, CODEDATA, ALIAS_CODEDATA) or p[1] != R | W or p[3] for p in ps): return self.ret(BAD_STATE)
        offs = [p[2] for p in ps]
        self.put(src, size // PAGE, ps[0][0], 0, None, True)
        for i, o in enumerate(offs): self.put(dst + i * PAGE, 1, STACK, R | W, o)
        self.ret(0)

    def svc_05(self, dst, src, size, *_):
        d, s = self.run(dst, size), self.run(src, size)
        if any(p is None or p[0] != STACK for p in d) or any(p is None or not p[3] for p in s): return self.ret(BAD_STATE)
        self.drop(dst, size // PAGE)
        self.put(src, size // PAGE, s[0][0], R | W, None)
        self.ret(0)

    def svc_06(self, out, _, va, *__):
        p = va // PAGE
        if va >= 1 << 39: a, b, info = 1 << 39, (1 << 64) - (1 << 39), (0x10, 0, 0)
        elif p in self.pages:
            k = tuple(self.pages[p][:2]) + (self.pages[p][3],)
            same = lambda q: q in self.pages and tuple(self.pages[q][:2]) + (self.pages[q][3],) == k
            a = p
            while same(a - 1): a -= 1
            b = p + 1
            while same(b): b += 1
            a, b, info = a * PAGE, (b - a) * PAGE, (k[0], 1 if k[2] else 0, k[1])
        else:
            lo = max((q + 1 for q in self.pages if q < p), default=0)
            hi = min((q for q in self.pages if q > p), default=(1 << 39) // PAGE)
            a, b, info = lo * PAGE, (hi - lo) * PAGE, (0, 0, 0)
        self.uc.mem_write(out, struct.pack("<QQIIIIII", a, b, info[0], info[1], info[2], 0, 0, 0))
        self.ret(0, 0)

    def svc_73(self, h, va, size, perm, *_):
        if h != 0xFFFF8001: return self.ret(BAD_HANDLE)
        if perm not in (0, R, R | W, R | X, X): return self.ret(BAD_PERM)
        ps = self.run(va, size)
        if any(p is None or p[0] not in (CODE, ALIAS_CODE) for p in ps) or len({(p[0], p[1]) for p in ps}) != 1: return self.ret(BAD_STATE)
        if self.blocks + 2 > self.blocks_max: return self.ret(NO_BLOCKS)
        st = ps[0][0]
        if perm & W: st = {CODE: CODEDATA, ALIAS_CODE: ALIAS_CODEDATA}[st]
        self.put(va, size // PAGE, st, perm, None, head=None)
        self.ret(0)

    def svc_77(self, h, dst, src, size, *_):
        if h != 0xFFFF8001: return self.ret(BAD_HANDLE)
        if (dst | src | size) & 0xFFF or not size: return self.ret(BAD_ADDR)
        for a, n in ((HEAP, HEAP_SIZE), (ALIAS, ALIAS_SIZE)):
            if dst < a + n and a < dst + size: return self.ret(BAD_REGION)
        if any(self.run(dst, size)): return self.ret(BAD_STATE)
        ps = self.run(src, size)
        if any(p is None or p[0] != NORMAL or p[1] != R | W or p[3] for p in ps): return self.ret(BAD_STATE)
        if self.blocks + 4 > self.blocks_max: return self.ret(NO_BLOCKS)
        self.put(src, size // PAGE, NORMAL, 0, None, True, head=True)
        self.put(dst, size // PAGE, ALIAS_CODE, 0, ps[0][2], head=True)
        self.ret(0)

    def svc_78(self, h, dst, src, size, *_):
        if h != 0xFFFF8001: return self.ret(BAD_HANDLE)
        d, s = self.run(dst, size), self.run(src, size)
        if any(p is None or p[0] not in (ALIAS_CODE, ALIAS_CODEDATA) for p in d) or len({p[0] for p in d}) != 1: return self.ret(BAD_STATE)
        if any(p is None or not p[3] for p in s) or any(a[2] != b[2] for a, b in zip(d, s)): return self.ret(BAD_STATE)
        if self.blocks + 4 > self.blocks_max: return self.ret(NO_BLOCKS)
        self.drop(dst, size // PAGE)
        self.put(src, size // PAGE, NORMAL, R | W, None)
        self.ret(0)

    # ---- threads and locks
    def svc_07(self, *_): self.exit_code = 98  # fatal_; a test that ends well uses SVC 0x7E

    def svc_08(self, _, entry, arg, sp, prio, core):
        t = self.thread(entry, arg, sp)
        self.ret(0, t.handle)

    def svc_09(self, h, *_):
        t = self.by_handle(h)
        if not t or t.started: return self.ret(BAD_HANDLE)
        t.started, t.state = True, "ready"
        self.ret(0)

    def svc_0a(self, *_):
        self.now.state = "dead"
        for t in self.threads:
            if t.joins and self.now.handle in t.joins and t.state == "sync":
                i = t.joins.index(self.now.handle)
                t.joins = None
                self.ready(t, 0)
                self.uc.context_restore(t.ctx)
                self.uc.reg_write(UC_ARM64_REG_X1, i)
                t.ctx = self.uc.context_save()

    def svc_0b(self, ns, *_):
        self.ret(0)
        self.now.pending = False
        if ns and ns < 2**63: self.wait("sleep", ns)

    def svc_0c(self, *_): self.ret(0, 0x2C)
    def svc_0d(self, *_): self.ret(0)
    def svc_0f(self, *_): self.ret(0)
    def svc_10(self, *_): self.ret(0)
    def svc_16(self, h, *_): self.ret(0)

    def svc_18(self, _, handles, n, timeout, *__):
        hs = [self.rd32(handles + 4 * i) for i in range(n & 0xFFFFFFFF)]
        for i, h in enumerate(hs):
            t = self.by_handle(h)
            if t is None: return self.ret(BAD_HANDLE)
            if t.state == "dead": return self.ret(0, i)
        if timeout == 0: return self.ret(TIMEOUT)
        self.now.joins = hs
        self.wait("sync", timeout)

    def svc_1a(self, owner, mutex, tag, *_):
        self.ret(0)
        if self.rd32(mutex) == (owner | WAITERS):
            self.now.lock, self.now.tag = mutex, tag
            self.wait("lock")

    def svc_1b(self, mutex, *_):
        self.ret(0)
        self.unlock(mutex)

    def svc_1c(self, mutex, key, tag, timeout, *_):
        self.unlock(mutex)
        self.now.key, self.now.mutex, self.now.tag = key, mutex, tag
        if timeout == 0: return self.ready(self.now, TIMEOUT)
        self.wr32(key, 1)
        self.wait("key", timeout)

    def svc_1d(self, key, count, *_):
        w = [t for t in self.threads if t.state == "key" and t.key == key]
        n = len(w) if count >= 2**31 else count & 0xFFFFFFFF
        for t in w[:n]: self.take_lock(t, t.mutex, t.tag)
        if len(w) <= n: self.wr32(key, 0)

    def svc_34(self, addr, kind, value, timeout, *_):
        v = self.rd32(addr)
        s = lambda x: x - (1 << 32) if x >> 31 else x
        value &= 0xFFFFFFFF
        go = {0: s(v) < s(value), 1: s(v) < s(value), 2: v == value}[kind & 0xFFFFFFFF]
        if not go: return self.ret(BAD_STATE2)
        if kind & 0xFFFFFFFF == 1: self.wr32(addr, v - 1)
        if timeout == 0: return self.ret(TIMEOUT)
        self.now.addr = addr
        self.wait("addr", timeout)

    def svc_35(self, addr, kind, value, count, *_):
        if kind & 0xFFFFFFFF == 1:
            if self.rd32(addr) != value & 0xFFFFFFFF: return self.ret(BAD_STATE2)
            self.wr32(addr, value + 1)
        elif kind & 0xFFFFFFFF == 2: raise SystemExit("horizon: SignalAndModifyByWaitingCount is not modelled")
        w = [t for t in self.threads if t.state == "addr" and t.addr == addr]
        n = count & 0xFFFFFFFF
        for t in w if n == 0 or n >= 2**31 else w[:n]: self.ready(t, 0)
        self.ret(0)

    # ---- the rest
    def svc_1e(self, *_): self.uc.reg_write(UC_ARM64_REG_X0, int(time.monotonic() * 19200000))
    def svc_1f(self, *_): self.ret(NOT_FOUND)
    def svc_21(self, *_): self.ret(BAD_HANDLE)

    def svc_25(self, _, h, *__):
        t = self.by_handle(h & 0xFFFFFFFF)
        self.ret(0, t.tid + 100) if t else self.ret(BAD_HANDLE)

    def svc_26(self, reason, arg, size, *_):
        self.dump()
        raise SystemExit("horizon: svcBreak(%#x, %#x, %#x)" % (reason, arg, size))

    def svc_27(self, p, n, *_):
        print(bytes(self.uc.mem_read(p, n)).decode("utf-8", "replace").rstrip("\n"))
        self.ret(0)

    def svc_28(self, rc, *_):
        if not self.in_exc: raise SystemExit("horizon: svcReturnFromException outside an exception")
        if rc & 0xFFFFFFFF:
            f = struct.unpack("<12QIIIIQ", self.uc.mem_read(PLR, 0x78))
            self.dump()
            raise SystemExit("horizon: the process gave up on an exception: %#x, pc %s, far %#x" % (rc, self.name(f[11]), f[16]))
        f = struct.unpack("<12QIIIIQ", self.uc.mem_read(PLR, 0x78))
        for i in range(9): self.uc.reg_write(GPR[i], f[i])
        self.uc.reg_write(UC_ARM64_REG_X30, f[9])
        self.uc.reg_write(SP, f[10])
        self.uc.reg_write(PC, f[11])
        self.uc.reg_write(PSTATE, f[12])
        self.in_exc = False

    def svc_29(self, _, kind, h, sub, *__):
        kind &= 0xFFFFFFFF
        if kind == 11: return self.ret(0, int.from_bytes(os.urandom(8), "little"))
        v = {2: ALIAS, 3: ALIAS_SIZE, 4: HEAP, 5: HEAP_SIZE, 6: self.heap_max + 0x200000, 7: 0, 12: ASLR, 13: ASLR_SIZE,
             14: STACKS, 15: STACKS_SIZE, 28: 0}.get(kind)
        self.ret(err(120)) if v is None else self.ret(0, v)

    def svc_7e(self, op, a, b, c, *_):
        try:
            if op == 0:
                p = os.path.join(self.root, bytes(self.uc.mem_read(a, 512)).split(b"\0")[0].decode())
                fd = os.open(p, b, 0o644)
                r = fd
            elif op == 1:
                d = os.read(a, c)
                self.uc.mem_write(b, d)
                r = len(d)
            elif op == 2: r = os.write(a, bytes(self.uc.mem_read(b, c)))
            elif op == 3: r = os.close(a) or 0
            elif op == 4: r = os.lseek(a, b if b < 2**63 else b - 2**64, c)
            elif op == 5: r = os.fstat(a).st_size
            elif op == 6: self.exit_code = r = a & 0xFF
            elif op == 7: r = os.unlink(os.path.join(self.root, bytes(self.uc.mem_read(a, 512)).split(b"\0")[0].decode())) or 0
            elif op == 8:  # as FAT: a name in use is refused
                p, q = (os.path.join(self.root, bytes(self.uc.mem_read(x, 512)).split(b"\0")[0].decode()) for x in (a, b))
                r = -17 if os.path.exists(q) else os.rename(p, q) or 0
        except OSError as e: r = -e.errno
        self.uc.reg_write(UC_ARM64_REG_X0, r & (2**64 - 1))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("--root", default=".")
    ap.add_argument("--heap", type=int, default=256, help="MB")
    ap.add_argument("--limit", type=int, default=60, help="seconds")
    ap.add_argument("--keep-x8", action="store_true", help="the kernel of switch/kernel/README.md")
    ap.add_argument("--emulator", action="store_true", help="Eden's kernel; for build.sh --emulator")
    ap.add_argument("--blocks", type=int, default=20000, help="KMemoryBlocks the kernel has for the program")
    a = ap.parse_args()
    m = Machine(a.elf, a.root, a.heap, a.keep_x8, a.emulator, a.blocks)
    code = m.go(a.limit)
    print("horizon: exit %d, %d exceptions, %d memory blocks at most, svcs %s" % (code, m.exceptions, m.blocks_most, " ".join("%x:%d" % x for x in sorted(m.counts.items()))))
    sys.exit(code)


if __name__ == "__main__":
    main()
