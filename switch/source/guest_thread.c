// The engine's threads, and the two thread-local blocks that have to coexist.
//
// Android code reads its thread block through TPIDR_EL0, chiefly the stack
// protector's canary at slot 5. libnx and newlib keep theirs behind
// TPIDRRO_EL0 and devkitA64 is built -mtp=soft, so nothing here uses
// TPIDR_EL0 and the kernel saves it per thread. Setting it once, before a
// thread enters the engine, is therefore enough: there is nothing to switch on
// the way in and out.
#include "guest_thread.h"
#include <errno.h>
#include <malloc.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define KEYS 128
#define EXCEPTION_STACK 0x8000
#define DEFAULT_STACK (1024 * 1024)

enum { L_EPERM = 1, L_ESRCH = 3, L_EAGAIN = 11, L_ENOMEM = 12, L_EBUSY = 16, L_EINVAL = 22, L_EDEADLK = 35, L_ETIMEDOUT = 110 };

typedef struct AtExit {
    struct AtExit* next;
    void (*fn)(void*);
    void* obj;
} AtExit;

struct GuestThread {
    uint64_t exc_lo, exc_hi;  // exception_entry.s reads these two first
    void* tls[16];            // TPIDR_EL0 points at tls[4]: bionic uses slots below it
    Thread thread;
    int tid;
    char name[16];
    void* (*fn)(void*);
    void* arg;
    void* ret;
    jmp_buf leave;
    bool created, detached;
    int done;
    int err;
    void* values[KEYS];
    AtExit* at_exit;
    GuestThread* next_dead;
};
_Static_assert(offsetof(GuestThread, exc_lo) == 0 && offsetof(GuestThread, exc_hi) == 8, "exception_entry.s");

uint64_t guest_stack_chk_guard;
static int g_next_tid = 1000;
static Mutex g_lock;
static GuestThread* g_dead;
static struct { bool used; void (*dtor)(void*); } g_keys[KEYS];
static uint64_t g_cores;

static GuestThread* current(void) {
    void** tp;
    __asm__("mrs %0, tpidr_el0" : "=r"(tp));
    return tp ? tp[1] : NULL;
}

static GuestThread* make(void) {
    GuestThread* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->exc_lo = (uint64_t)memalign(16, EXCEPTION_STACK);
    if (!t->exc_lo) {
        free(t);
        return NULL;
    }
    t->exc_hi = t->exc_lo + EXCEPTION_STACK;
    t->tid = __atomic_fetch_add(&g_next_tid, 1, __ATOMIC_RELAXED);
    return t;
}

static void enter(GuestThread* t) {
    if (!guest_stack_chk_guard) guest_stack_chk_guard = randomGet64() & ~0xFFull;
    void** tp = &t->tls[4];
    tp[0] = tp;
    tp[1] = t;
    tp[5] = (void*)guest_stack_chk_guard;
    __asm__("msr tpidr_el0, %0" :: "r"(tp));
}

GuestThread* guest_attach(void) {
    GuestThread* t = current();
    if (t) return t;
    t = make();
    if (!t) fatal_("no memory for a thread block");
    t->thread = *threadGetSelf();
    enter(t);
    return t;
}

int guest_tid(void) {
    GuestThread* t = current();
    return t ? t->tid : 0;
}

// The engine's errno is its own word, so a value is renumbered once: whatever
// newlib has left since the last look is taken over here. The engine clearing
// errno calls this too, which is what discards a stale one.
int* guest_errno(void) {
    GuestThread* t = guest_attach();
    if (errno) {
        t->err = linux_errno(errno);
        errno = 0;
    }
    return &t->err;
}

static void destroy(GuestThread* t) {
    threadWaitForExit(&t->thread);
    Result rc = threadClose(&t->thread);
    if (R_FAILED(rc)) logf_("thread %d: threadClose: %#x", t->tid, rc);
    free((void*)t->exc_lo);
    free(t);
}

// A detached thread cannot free the stack it is running on, so the next
// thread to be created frees it.
static void reap(void) {
    mutexLock(&g_lock);
    GuestThread* t = g_dead;
    g_dead = NULL;
    mutexUnlock(&g_lock);
    while (t) {
        GuestThread* next = t->next_dead;
        destroy(t);
        t = next;
    }
}

static void run_destructors(GuestThread* t) {
    while (t->at_exit) {  // bionic runs C++ thread_local destructors first
        AtExit* a = t->at_exit;
        t->at_exit = a->next;
        a->fn(a->obj);
        free(a);
    }
    for (int round = 0; round < 4; round++) {
        bool any = false;
        for (int k = 0; k < KEYS; k++) {
            void* v = t->values[k];
            void (*d)(void*) = g_keys[k].dtor;
            if (!v || !g_keys[k].used) continue;
            t->values[k] = NULL;
            if (d) {
                d(v);
                any = true;
            }
        }
        if (!any) break;
    }
}

static void thread_main(void* p) {
    GuestThread* t = p;
    enter(t);
    if (!setjmp(t->leave)) t->ret = t->fn(t->arg);
    run_destructors(t);
    mutexLock(&g_lock);
    t->done = 1;
    if (t->detached) {
        t->next_dead = g_dead;
        g_dead = t;
    }
    mutexUnlock(&g_lock);
    threadExit();
}

int g_pthread_create(g_pthread_t* out, const g_attr_t* attr, void* (*fn)(void*), void* arg) {
    reap();
    GuestThread* t = make();
    if (!t) return L_EAGAIN;
    t->fn = fn;
    t->arg = arg;
    t->created = true;
    t->detached = attr && (attr->flags & 1);
    size_t stack = attr && attr->stack_size ? attr->stack_size : DEFAULT_STACK;
    if (stack < 0x10000) stack = 0x10000;  // this port's own calls run on it too
    stack = ALIGN_UP(stack, PAGE);
    // 0x3B is the one priority Horizon time-slices on the application cores.
    // At any other, a thread that spins starves the rest of its core.
    Result rc = threadCreate(&t->thread, thread_main, t, NULL, stack, 0x3B, -2);
    for (int tries = 0; rc == 0xd401 && tries < 8; tries++) {
        // The heap gave memory with a kernel attribute (e.g. IsBorrowed); try a fresh chunk.
        void* alt = memalign(PAGE, stack);
        if (!alt) break;
        rc = threadCreate(&t->thread, thread_main, t, alt, stack, 0x3B, -2);
        if (R_SUCCEEDED(rc)) break;
        if (rc != 0xd401) free(alt);
    }
    if (R_FAILED(rc)) {
        logf_("threadCreate, %zu KB of stack: %#x", stack >> 10, rc);
        free((void*)t->exc_lo);
        free(t);
        return L_EAGAIN;
    }
    if (!g_cores) svcGetInfo(&g_cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    uint64_t usable = g_cores & 7;  // core 3 belongs to the system
    if (usable) {
        int core = t->tid % 3;
        while (!(usable >> core & 1)) core = (core + 1) % 3;
        svcSetThreadCoreMask(t->thread.handle, core, usable);
    }
    *out = (g_pthread_t)t;
    rc = threadStart(&t->thread);
    if (R_FAILED(rc)) {
        logf_("threadStart: %#x", rc);
        threadClose(&t->thread);
        free((void*)t->exc_lo);
        free(t);
        return L_EAGAIN;
    }
    return 0;
}

int g_pthread_join(g_pthread_t p, void** ret) {
    GuestThread* t = (GuestThread*)p;
    if (!t || !t->created || t->detached) return L_EINVAL;
    if (t == current()) return L_EDEADLK;
    threadWaitForExit(&t->thread);
    if (ret) *ret = t->ret;
    destroy(t);
    return 0;
}

int g_pthread_detach(g_pthread_t p) {
    GuestThread* t = (GuestThread*)p;
    if (!t || !t->created || t->detached) return L_EINVAL;
    mutexLock(&g_lock);
    t->detached = true;
    if (t->done) {
        t->next_dead = g_dead;
        g_dead = t;
    }
    mutexUnlock(&g_lock);
    return 0;
}

void g_pthread_exit(void* ret) {
    GuestThread* t = guest_attach();
    if (!t->created) fatal_("pthread_exit on the main thread");
    t->ret = ret;
    longjmp(t->leave, 1);
}

g_pthread_t g_pthread_self(void) { return (g_pthread_t)guest_attach(); }
int g_pthread_equal(g_pthread_t a, g_pthread_t b) { return a == b; }

int g_pthread_setname_np(g_pthread_t p, const char* name) {
    if (strlen(name) > 15) return 34;
    snprintf(((GuestThread*)p)->name, 16, "%s", name);
    return 0;
}

int g_pthread_getname_np(g_pthread_t p, char* out, size_t len) {
    if (len < 16) return 34;
    memcpy(out, ((GuestThread*)p)->name, 16);
    return 0;
}

int g_pthread_getattr_np(g_pthread_t p, g_attr_t* a) {
    GuestThread* t = (GuestThread*)p;
    memset(a, 0, sizeof *a);
    a->stack_base = t->thread.stack_mirror;
    a->stack_size = t->thread.stack_sz;
    a->guard_size = PAGE;
    a->flags = t->detached;
    return 0;
}

// Horizon's priorities are not Linux's and the engine's threads all share one,
// for the reason given at threadCreate. SCHED_OTHER is the true answer; asking
// for another policy is refused as it is for an unprivileged Linux process.
int g_pthread_getschedparam(g_pthread_t t, int* policy, int* param) {
    *policy = 0;
    *param = 0;
    return 0;
}
int g_pthread_setschedparam(g_pthread_t t, int policy, const int* param) { return policy ? L_EPERM : *param ? L_EINVAL : 0; }
int g_pthread_kill(g_pthread_t p, int sig) {
    if (((GuestThread*)p)->done) return L_ESRCH;
    return sig ? L_EINVAL : 0;  // there are no signals
}

int g_pthread_attr_init(g_attr_t* a) {
    memset(a, 0, sizeof *a);
    a->stack_size = DEFAULT_STACK;
    a->guard_size = PAGE;
    return 0;
}
int g_pthread_attr_destroy(g_attr_t* a) { return 0; }
int g_pthread_attr_setdetachstate(g_attr_t* a, int s) {
    if (s != 0 && s != 1) return L_EINVAL;
    a->flags = (a->flags & ~1u) | (uint32_t)s;
    return 0;
}
int g_pthread_attr_setstacksize(g_attr_t* a, size_t n) {
    if (n < 16384) return L_EINVAL;
    a->stack_size = n;
    return 0;
}
int g_pthread_attr_getstack(const g_attr_t* a, void** base, size_t* size) {
    *base = a->stack_base;
    *size = a->stack_size;
    return 0;
}
int g_pthread_attr_setschedparam(g_attr_t* a, const int* param) {
    a->priority = *param;
    return 0;
}

// w[0] is laid out as bionic's static initialisers have it, type in bits
// 14-15; an all-zero mutex is an unlocked one for libnx as well.
enum { MUTEX_RECURSIVE = 1, MUTEX_ERRORCHECK = 2 };
#define M_TYPE(m) (((m)->w[0] >> 14) & 3)
#define M_LOCK(m) ((Mutex*)&(m)->w[1])
#define M_OWNER(m) ((m)->w[2])
#define M_COUNT(m) ((m)->w[3])

int g_pthread_mutexattr_init(int64_t* a) { *a = 0; return 0; }
int g_pthread_mutexattr_destroy(int64_t* a) { return 0; }
int g_pthread_mutexattr_settype(int64_t* a, int type) {
    if (type < 0 || type > 2) return L_EINVAL;
    *a = type;
    return 0;
}
int g_pthread_mutex_init(g_mutex_t* m, const int64_t* a) {
    memset(m, 0, sizeof *m);
    if (a) m->w[0] = (int)(*a & 3) << 14;
    return 0;
}
int g_pthread_mutex_destroy(g_mutex_t* m) { return *M_LOCK(m) ? L_EBUSY : 0; }

static int lock(g_mutex_t* m, bool wait) {
    int type = M_TYPE(m);
    if (type) {
        int self = (int)threadGetCurHandle();
        if (__atomic_load_n(&M_OWNER(m), __ATOMIC_RELAXED) == self) {
            if (type == MUTEX_ERRORCHECK) return wait ? L_EDEADLK : L_EBUSY;
            M_COUNT(m)++;
            return 0;
        }
        if (wait) mutexLock(M_LOCK(m));
        else if (!mutexTryLock(M_LOCK(m))) return L_EBUSY;
        __atomic_store_n(&M_OWNER(m), self, __ATOMIC_RELAXED);
        M_COUNT(m) = 1;
        return 0;
    }
    if (wait) mutexLock(M_LOCK(m));
    else if (!mutexTryLock(M_LOCK(m))) return L_EBUSY;
    return 0;
}
int g_pthread_mutex_lock(g_mutex_t* m) { return lock(m, true); }
int g_pthread_mutex_trylock(g_mutex_t* m) { return lock(m, false); }
int g_pthread_mutex_unlock(g_mutex_t* m) {
    if (M_TYPE(m)) {
        if (M_OWNER(m) != (int)threadGetCurHandle()) return L_EPERM;
        if (--M_COUNT(m)) return 0;
        __atomic_store_n(&M_OWNER(m), 0, __ATOMIC_RELAXED);
    }
    mutexUnlock(M_LOCK(m));
    return 0;
}

bool guest_clock(int clock, struct timespec* out) {
    switch (clock) {
    case 0: case 5: {  // REALTIME, REALTIME_COARSE
        return clock_gettime(CLOCK_REALTIME, out) == 0;
    }
    case 1: case 4: case 6: case 7: {  // MONOTONIC, _RAW, _COARSE, BOOTTIME
        uint64_t ns = armTicksToNs(armGetSystemTick());
        out->tv_sec = ns / 1000000000;
        out->tv_nsec = ns % 1000000000;
        return true;
    }
    case 3: {  // THREAD_CPUTIME. PROCESS_CPUTIME has no counterpart here.
        u64 ticks = 0;
        if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, threadGetCurHandle(), UINT64_MAX))) return false;
        uint64_t ns = armTicksToNs(ticks);
        out->tv_sec = ns / 1000000000;
        out->tv_nsec = ns % 1000000000;
        return true;
    }
    }
    return false;
}

// w[0]: 1 when timed waits are on CLOCK_MONOTONIC. w[1]: libnx's CondVar.
#define C_VAR(c) ((CondVar*)&(c)->w[1])
int g_pthread_condattr_init(int64_t* a) { *a = 0; return 0; }
int g_pthread_condattr_destroy(int64_t* a) { return 0; }
int g_pthread_condattr_setclock(int64_t* a, int clock) {
    if (clock != 0 && clock != 1) return L_EINVAL;
    *a = clock;
    return 0;
}
int g_pthread_cond_init(g_cond_t* c, const int64_t* a) {
    memset(c, 0, sizeof *c);
    if (a) c->w[0] = (int)*a;
    return 0;
}
int g_pthread_cond_destroy(g_cond_t* c) { return 0; }
int g_pthread_cond_signal(g_cond_t* c) { condvarWakeOne(C_VAR(c)); return 0; }
int g_pthread_cond_broadcast(g_cond_t* c) { condvarWakeAll(C_VAR(c)); return 0; }

static int cond_wait(g_cond_t* c, g_mutex_t* m, uint64_t ns) {
    int owner = M_OWNER(m), count = M_COUNT(m);
    // The kernel writes this word and fails, rather than faults, on a page not
    // yet backed.
    __atomic_fetch_add(&c->w[1], 0, __ATOMIC_RELAXED);
    if (M_TYPE(m)) {
        M_COUNT(m) = 0;
        __atomic_store_n(&M_OWNER(m), 0, __ATOMIC_RELAXED);
    }
    Result rc = condvarWaitTimeout(C_VAR(c), M_LOCK(m), ns);
    if (M_TYPE(m)) {
        __atomic_store_n(&M_OWNER(m), owner, __ATOMIC_RELAXED);
        M_COUNT(m) = count;
    }
    return R_SUCCEEDED(rc) ? 0 : L_ETIMEDOUT;
}
int g_pthread_cond_wait(g_cond_t* c, g_mutex_t* m) { return cond_wait(c, m, UINT64_MAX); }
int g_pthread_cond_timedwait(g_cond_t* c, g_mutex_t* m, const struct timespec* ts) {
    if (ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000) return L_EINVAL;
    struct timespec now;
    guest_clock(c->w[0], &now);
    int64_t s = ts->tv_sec - now.tv_sec;
    if (s > 1000000000) s = 1000000000;
    int64_t ns = s * 1000000000 + (ts->tv_nsec - now.tv_nsec);
    return cond_wait(c, m, ns > 0 ? ns : 0);
}

_Static_assert(sizeof(RwLock) <= sizeof(g_rwlock_t), "libnx RwLock fits bionic's");
int g_pthread_rwlock_init(g_rwlock_t* l, const void* a) { memset(l, 0, sizeof *l); return 0; }
int g_pthread_rwlock_destroy(g_rwlock_t* l) { return 0; }
int g_pthread_rwlock_rdlock(g_rwlock_t* l) { rwlockReadLock((RwLock*)l); return 0; }
int g_pthread_rwlock_wrlock(g_rwlock_t* l) { rwlockWriteLock((RwLock*)l); return 0; }
int g_pthread_rwlock_unlock(g_rwlock_t* l) {
    if (rwlockIsWriteLockHeldByCurrentThread((RwLock*)l)) rwlockWriteUnlock((RwLock*)l);
    else rwlockReadUnlock((RwLock*)l);
    return 0;
}

int g_pthread_once(int* once, void (*fn)(void)) {
    int was = 0;
    if (__atomic_load_n(once, __ATOMIC_ACQUIRE) == 2) return 0;
    if (__atomic_compare_exchange_n(once, &was, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        fn();
        __atomic_store_n(once, 2, __ATOMIC_RELEASE);
        return 0;
    }
    while (__atomic_load_n(once, __ATOMIC_ACQUIRE) != 2) svcSleepThread(50000);
    return 0;
}

int g_pthread_key_create(g_key_t* k, void (*dtor)(void*)) {
    mutexLock(&g_lock);
    int r = L_EAGAIN;
    for (int i = 0; i < KEYS && r; i++) {
        if (g_keys[i].used) continue;
        g_keys[i].used = true;
        g_keys[i].dtor = dtor;
        *k = i;
        r = 0;
    }
    mutexUnlock(&g_lock);
    return r;
}
int g_pthread_key_delete(g_key_t k) {
    if (k < 0 || k >= KEYS || !g_keys[k].used) return L_EINVAL;
    g_keys[k].used = false;
    g_keys[k].dtor = NULL;
    return 0;
}
void* g_pthread_getspecific(g_key_t k) { return k < 0 || k >= KEYS ? NULL : guest_attach()->values[k]; }
int g_pthread_setspecific(g_key_t k, const void* v) {
    if (k < 0 || k >= KEYS || !g_keys[k].used) return L_EINVAL;
    guest_attach()->values[k] = (void*)v;
    return 0;
}

_Static_assert(sizeof(Semaphore) <= sizeof(g_sem_t), "libnx Semaphore fits bionic's");
int g_sem_init(g_sem_t* s, int shared, unsigned v) { semaphoreInit((Semaphore*)s, v); return 0; }
int g_sem_destroy(g_sem_t* s) { return 0; }
int g_sem_post(g_sem_t* s) { semaphoreSignal((Semaphore*)s); return 0; }
int g_sem_wait(g_sem_t* s) { semaphoreWait((Semaphore*)s); return 0; }

int g_cxa_thread_atexit_impl(void (*fn)(void*), void* obj, void* dso) {
    AtExit* a = malloc(sizeof *a);
    if (!a) return -1;
    GuestThread* t = guest_attach();
    *a = (AtExit){t->at_exit, fn, obj};
    t->at_exit = a;
    return 0;
}
