// The Linux system calls the engine makes for itself, arm64 numbering, results
// as the kernel gives them. Reached from syscall() and from a raw `svc #0`.
#include "posix.h"
#include "guest_thread.h"
#include <string.h>
#include <unistd.h>

// ---- futex

enum { F_WAIT, F_WAKE, F_REQUEUE = 3, F_CMP_REQUEUE, F_WAIT_BITSET = 9, F_WAKE_BITSET };

typedef struct Sleeper {
    struct Sleeper *next, *prev;
    uint32_t* addr;
    uint32_t mask;
    bool woken;
    CondVar cv;
} Sleeper;

// One lock for the queue: a requeue moves a waiter between words, and with a
// lock per word the mover and the sleeper would have to agree on which.
static Mutex g_futex_lock;
static Sleeper g_queue = {&g_queue, &g_queue, NULL, 0, false, 0};

int64_t guest_futex(uint32_t* addr, int op, uint32_t val, const struct timespec* ts, uint32_t* addr2, uint32_t val3) {
    int cmd = op & 0x7F;
    if ((uint64_t)addr & 3) return -LE_INVAL;
    switch (cmd) {
    case F_WAIT:
    case F_WAIT_BITSET: {
        uint32_t mask = cmd == F_WAIT ? ~0u : val3;
        if (!mask) return -LE_INVAL;
        uint64_t deadline = UINT64_MAX;
        if (ts) {
            if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000) return -LE_INVAL;
            uint64_t t = ts->tv_sec > 1000000000 ? 1000000000000000000ull : ts->tv_sec * 1000000000ull + ts->tv_nsec;
            uint64_t now = armTicksToNs(armGetSystemTick());
            if (cmd == F_WAIT) {
                deadline = now + t;
            } else if (op & 256) {  // FUTEX_CLOCK_REALTIME
                struct timespec w;
                guest_clock(0, &w);
                uint64_t wall = w.tv_sec * 1000000000ull + w.tv_nsec;
                deadline = t > wall ? (t - wall > UINT64_MAX / 2 ? UINT64_MAX : now + (t - wall)) : now;
            } else {
                deadline = t;
            }
        }
        mutexLock(&g_futex_lock);
        if (__atomic_load_n(addr, __ATOMIC_SEQ_CST) != val) {
            mutexUnlock(&g_futex_lock);
            return -LE_AGAIN;
        }
        Sleeper w = {&g_queue, g_queue.prev, addr, mask, false, 0};  // woken in order
        w.prev->next = &w;
        g_queue.prev = &w;
        while (!w.woken) {
            uint64_t now = armTicksToNs(armGetSystemTick());
            if (deadline != UINT64_MAX && now >= deadline) break;
            condvarWaitTimeout(&w.cv, &g_futex_lock, deadline == UINT64_MAX ? UINT64_MAX : deadline - now);
        }
        w.prev->next = w.next;
        w.next->prev = w.prev;
        mutexUnlock(&g_futex_lock);
        return w.woken ? 0 : -LE_TIMEDOUT;
    }
    case F_WAKE:
    case F_WAKE_BITSET:
    case F_REQUEUE:
    case F_CMP_REQUEUE: {
        bool moving = cmd == F_REQUEUE || cmd == F_CMP_REQUEUE;
        uint32_t mask = cmd == F_WAKE_BITSET ? val3 : ~0u, move = moving ? (uint32_t)(uint64_t)ts : 0;
        if (!mask) return -LE_INVAL;
        int64_t n = 0;
        uint32_t woke = 0, moved = 0;
        mutexLock(&g_futex_lock);
        if (cmd == F_CMP_REQUEUE && __atomic_load_n(addr, __ATOMIC_SEQ_CST) != val3) {
            mutexUnlock(&g_futex_lock);
            return -LE_AGAIN;
        }
        for (Sleeper* w = g_queue.next; w != &g_queue; w = w->next) {
            if (w->addr != addr || w->woken || !(w->mask & mask)) continue;
            if (woke < val) {
                w->woken = true;
                condvarWakeOne(&w->cv);
                woke++;
            } else if (moved < move) {
                w->addr = addr2;
                moved++;
            } else {
                break;
            }
        }
        n = woke + (cmd == F_CMP_REQUEUE ? moved : 0);
        mutexUnlock(&g_futex_lock);
        return n;
    }
    }
    logf_("futex operation %d is not implemented", cmd);
    return -LE_NOSYS;
}

// ---- the table

static int64_t sleep_for(const struct timespec* t) {
    if (t->tv_sec < 0 || t->tv_nsec < 0 || t->tv_nsec >= 1000000000) return -LE_INVAL;
    svcSleepThread(t->tv_sec * 1000000000ll + t->tv_nsec);
    return 0;
}

static int64_t ns_of(const struct timespec* t) { return t ? t->tv_sec * 1000000000ll + t->tv_nsec : -1; }

int guest_uname(void* out) {
    char(*u)[65] = out;
    memset(out, 0, 6 * 65);
    strcpy(u[0], "Linux");
    strcpy(u[1], "localhost");
    strcpy(u[2], "4.4.0-horizon");
    strcpy(u[3], "#1");
    strcpy(u[4], "aarch64");
    return 0;
}

typedef struct {
    int64_t uptime;
    uint64_t loads[3], total, free, shared, buffer, swap, freeswap;
    uint16_t procs, pad;
    uint64_t totalhigh, freehigh;
    uint32_t unit;
} LinuxSysinfo;
_Static_assert(sizeof(LinuxSysinfo) == 112, "linux/sysinfo.h");

int guest_sysinfo(void* out) {
    LinuxSysinfo* s = out;
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    extern char* fake_heap_end;
    memset(s, 0, sizeof *s);
    s->uptime = armTicksToNs(armGetSystemTick()) / 1000000000;
    s->total = total;
    s->free = total - used + (uint64_t)(fake_heap_end - (char*)sbrk(0));
    s->procs = 1;
    s->unit = 1;
    return 0;
}

int64_t guest_prctl(int op, uint64_t arg) {
    GuestThread* t = guest_attach();
    if (op == 15) return -g_pthread_setname_np((g_pthread_t)t, (const char*)arg);
    if (op == 16) return -g_pthread_getname_np((g_pthread_t)t, (char*)arg, 16);
    if (op == 3) return 1;                          // PR_GET_DUMPABLE
    if (op == 4) return arg <= 1 ? 0 : -LE_INVAL;   // PR_SET_DUMPABLE: there are no dumps to allow
    if (op == 0x53564d41) return -LE_INVAL;         // PR_SET_VMA: a name for a mapping, refused as an old kernel does
    logf_("prctl(%d) is not implemented", op);
    return -LE_INVAL;
}

static bool relative_to_dir(int dirfd, const char* path) { return dirfd != -100 && path && *path != '/'; }

int64_t guest_syscall(uint64_t nr, const uint64_t a[6]) {
#define P(i) ((void*)a[i])
#define I(i) ((int)a[i])
    switch (nr) {
    case 17: return k_getcwd(P(0), a[1]);
    case 19: return k_eventfd((unsigned)a[0], I(1));
    case 20: return k_epoll_create(I(0));
    case 21: return k_epoll_ctl(I(0), I(1), I(2), P(3));
    case 22: return k_epoll_wait(I(0), P(1), I(2), I(3) < 0 ? -1 : I(3) * 1000000ll);
    case 25: return k_fcntl(I(0), I(1), a[2]);
    case 29: return k_ioctl(I(0), a[1], P(2));
    case 34: return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : k_mkdir(P(1), I(2));
    case 35: return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : I(2) & 0x200 ? k_rmdir(P(1)) : k_unlink(P(1));
    case 43: return k_statfs(P(0), P(1));
    case 44: return k_fstatfs(I(0), P(1));
    case 46: return k_ftruncate(I(0), (int64_t)a[1]);
    case 48: return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : k_access(P(1), I(2));
    case 56: return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : k_open(P(1), I(2), I(3));
    case 57: return k_close(I(0));
    case 59: return k_pipe(P(0), I(1));
    case 62: return k_lseek(I(0), (int64_t)a[1], I(2));
    case 63: return k_read(I(0), P(1), a[2]);
    case 64: return k_write(I(0), P(1), a[2]);
    case 65: return k_readv(I(0), P(1), I(2));
    case 66: return k_writev(I(0), P(1), I(2));
    case 67: return k_pread(I(0), P(1), a[2], (int64_t)a[3]);
    case 68: return k_pwrite(I(0), P(1), a[2], (int64_t)a[3]);
    case 73: return k_poll(P(0), a[1], ns_of(P(2)));
    case 78: return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : k_readlink(P(1), P(2), a[3]);
    case 79:
        if (P(1) && !*(char*)P(1) && (I(3) & 0x1000)) return k_fstat(I(0), P(2));
        return relative_to_dir(I(0), P(1)) ? -LE_NOSYS : k_stat(P(1), P(2));
    case 80: return k_fstat(I(0), P(1));
    case 82: return k_fsync(I(0));
    case 85: return k_timerfd_create(I(0), I(1));
    case 86: return k_timerfd_settime(I(0), I(1), P(2), P(3));
    case 93: g_pthread_exit((void*)a[0]);
    case 94: fatal_("the engine called exit_group(%d)", I(0));
    case 98: return guest_futex(P(0), I(1), (uint32_t)a[2], P(3), P(4), (uint32_t)a[5]);
    case 101: return sleep_for(P(0));
    case 113: return guest_clock(I(0), P(1)) ? 0 : -LE_INVAL;
    case 115: {  // clock_nanosleep
        const struct timespec* t = P(2);
        struct timespec now;
        if (!(I(1) & 1)) return sleep_for(t);
        if (!guest_clock(I(0), &now)) return -LE_INVAL;
        int64_t ns = ns_of(t) - ns_of(&now);
        if (ns > 0) svcSleepThread(ns);
        return 0;
    }
    case 123: {  // sched_getaffinity
        if (a[1] < 8) return -LE_INVAL;
        u64 mask = 0;
        svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
        *(uint64_t*)P(2) = mask & 0xF;
        return 8;
    }
    case 124: svcSleepThread(YieldType_WithCoreMigration); return 0;
    case 135: {  // rt_sigprocmask: Horizon has no POSIX signals
        uint64_t sz = a[3];
        if (a[2] && sz) memset(P(2), 0, sz < 128 ? sz : 128);
        return 0;
    }
    case 160: return guest_uname(P(0));
    case 167: return guest_prctl(I(0), a[1]);
    case 172: return getpid();
    case 173: return 0;
    case 174: case 175: case 176: case 177: return 10000;  // the first uid Android gives an app
    case 178: return guest_tid();
    case 179: return guest_sysinfo(P(0));
    case 198: return k_socket(I(0), I(1), I(2));
    case 199: return k_socketpair(I(0), I(1), I(2), P(3));
    case 200: return k_bind(I(0), P(1), (uint32_t)a[2]);
    case 201: return k_listen(I(0), I(1));
    case 202: return k_accept4(I(0), P(1), P(2), 0);
    case 203: return k_connect(I(0), P(1), (uint32_t)a[2]);
    case 204: return k_getsockname(I(0), P(1), P(2));
    case 205: return k_getpeername(I(0), P(1), P(2));
    case 206: return k_sendto(I(0), P(1), a[2], I(3), P(4), (uint32_t)a[5]);
    case 207: return k_recvfrom(I(0), P(1), a[2], I(3), P(4), P(5));
    case 208: return k_setsockopt(I(0), I(1), I(2), P(3), (uint32_t)a[4]);
    case 209: return k_getsockopt(I(0), I(1), I(2), P(3), P(4));
    case 210: return k_shutdown(I(0), I(1));
    case 211: return k_sendmsg(I(0), P(1), I(2));
    case 212: return k_recvmsg(I(0), P(1), I(2));
    case 215: return vmem_munmap(a[0], a[1]);
    case 216: return vmem_mremap(a[0], a[1], a[2], I(3));
    // A thread needs a libnx TLS block and a stack Horizon mapped, which a raw
    // clone cannot be given. pthread_create is the way in.
    case 220: logf_("clone(%#llx) refused", (unsigned long long)a[0]); return -LE_PERM;
    case 222: return vmem_mmap(a[0], a[1], I(2), I(3), I(4), (int64_t)a[5]);
    case 226: return vmem_mprotect(a[0], a[1], I(2));
    case 227: return 0;  // msync: no mapping here is shared with a file
    case 233: return vmem_madvise(a[0], a[1], I(2));
    case 242: return k_accept4(I(0), P(1), P(2), I(3));
    case 278: return k_random(P(0), a[1]);
    }
    logf_("system call %llu is not implemented", (unsigned long long)nr);
    return -LE_NOSYS;
}
