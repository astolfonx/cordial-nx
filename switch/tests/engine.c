// Stands in for the engine: an Android arm64 library that does, through
// bionic's names, what docs/vr/dynarmic-design.md says libroblox.so does.
// It is loaded by test_main.c. Returns the number of failed checks.
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef unsigned long size_t;
typedef struct { long s, ns; } ts_t;
typedef struct { long w[5]; } mutex_t;
typedef struct { int w[12]; } cond_t;
typedef struct { u64 w[7]; } attr_t;
typedef struct { u32 events; u64 data; } ep_t;

int printf(const char*, ...);
int snprintf(char*, size_t, const char*, ...);
void* memset(void*, int, size_t);
int strcmp(const char*, const char*);
char* strstr(const char*, const char*);
void* mmap(void*, size_t, int, int, int, long);
int munmap(void*, size_t);
int mprotect(void*, size_t, int);
int madvise(void*, size_t, int);
int* __errno(void);
int pthread_create(long*, const attr_t*, void* (*)(void*), void*);
int pthread_join(long, void**);
int pthread_mutex_lock(mutex_t*);
int pthread_mutex_unlock(mutex_t*);
int pthread_cond_wait(cond_t*, mutex_t*);
int pthread_cond_timedwait(cond_t*, mutex_t*, const ts_t*);
int pthread_cond_broadcast(cond_t*);
int pthread_key_create(int*, void (*)(void*));
int pthread_setspecific(int, const void*);
int clock_gettime(int, ts_t*);
int open(const char*, int, ...);
long read(int, void*, size_t);
long write(int, const void*, size_t);
int close(int);
long lseek(int, long, int);
int pipe(int*);
int fcntl(int, int, ...);
int epoll_create1(int);
int epoll_ctl(int, int, int, ep_t*);
int epoll_wait(int, ep_t*, int, int);
int eventfd(u32, int);
long syscall(long, ...);
int usleep(u32);
void* dlsym(void*, const char*);
int dl_iterate_phdr(int (*)(void*, size_t, void*), void*);
u64 getauxval(u64);
int nobody_has_this(int) __attribute__((weak));

static int failed;
static const char* step;
extern const char* AMEDIAFORMAT_KEY_WIDTH;
void *AMediaFormat_new(void), *AMediaCodec_createDecoderByType(const char*);
int AMediaFormat_delete(void*), AMediaFormat_getInt32(void*, const char*, int*);
void AMediaFormat_setInt32(void*, const char*, int), AMediaFormat_setString(void*, const char*, const char*);
void AMediaFormat_setFloat(void*, const char*, float);
const char* AMediaFormat_toString(void*);
#define CHECK(x) do { if (!(x)) { failed++; printf("    FAILED %s: line %d: %s\n", step, __LINE__, #x); } } while (0)

static volatile int ctor_ran;
__attribute__((constructor)) static void ctor(void) { ctor_ran++; }
static int data_word = 7;
static int* const relro_pointer = &data_word;  // needs a relocation, then sealing
int bss[5000];

static u64 tls(int slot) {
    u64 t;
    __asm__("mrs %0, tpidr_el0" : "=r"(t));
    return ((u64*)t)[slot];
}

// ---- memory
static void flush(void* p) { __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %0\n dsb ish\n isb" : : "r"(p) : "memory"); }
static void memory(void) {
    step = "reserve 4 GB, touch little";
    u8* p = mmap(0, 4ul << 30, 0, 0x22, -1, 0);
    CHECK(p != (u8*)-1);
    CHECK(mprotect(p + (1ul << 30), 1 << 20, 3) == 0);
    p[(1ul << 30) + 5] = 9;
    CHECK(p[(1ul << 30) + 5] == 9 && p[(1ul << 30) + 0xFFFFF] == 0);
    step = "madvise(DONTNEED) zeroes";
    CHECK(madvise(p + (1ul << 30), 1 << 20, 4) == 0);
    CHECK(p[(1ul << 30) + 5] == 0);
    step = "one page of a granule";
    p[(1ul << 30) + 0x1000] = 1;
    CHECK(mprotect(p + (1ul << 30) + 0x1000, 0x1000, 1) == 0);
    p[(1ul << 30) + 0x2000] = 3;
    CHECK(p[(1ul << 30) + 0x1000] == 1 && p[(1ul << 30) + 0x2000] == 3);
    CHECK(munmap(p, 4ul << 30) == 0);

    // The kernel describes memory in blocks and has few. 64 KB at a time this
    // takes 1280 of the 600 that build.sh allows.
    step = "40 MB, all of it touched";
    p = mmap(0, 40ul << 20, 3, 0x22, -1, 0);
    CHECK(p != (u8*)-1);
    for (u64 at = 0; p != (u8*)-1 && at < 40ul << 20; at += 0x10000) p[at] = 1;
    CHECK(p[(40ul << 20) - 0x10000] == 1 && munmap(p, 40ul << 20) == 0);
    step = "a hole in a reservation";
    p = mmap(0, 8ul << 20, 3, 0x22, -1, 0);
    p[0] = 1, p[0x2F0000] = 2, p[0x3FFFFF] = 3, p[0x400000] = 4;
    CHECK(munmap(p + 0x2F0000, 0x110000) == 0 && p[0] == 1 && p[0x400000] == 4);
    CHECK(mmap(p + 0x2F0000, 0x110000, 3, 0x32, -1, 0) == p + 0x2F0000 && !p[0x2F0000] && !p[0x3FFFFF]);
    CHECK(munmap(p, 8ul << 20) == 0);

    step = "code: write, seal, run, rewrite, run";
    u32* c = mmap(0, 0x4000, 3, 0x22, -1, 0);
    c[0] = 0x52800540, c[1] = 0xd65f03c0;  // mov w0, #42; ret
    CHECK(mprotect(c, 0x4000, 5) == 0);
    flush(c);
    CHECK(((int (*)(void))c)() == 42);
    CHECK(mprotect(c, 0x4000, 3) == 0);
    c[0] = 0x528000e0;  // 7
    CHECK(mprotect(c, 0x4000, 5) == 0);
    flush(c);
    CHECK(((int (*)(void))c)() == 7);
    CHECK(munmap(c, 0x4000) == 0);
    step = "a megabyte of code, in and out of being data";
    c = mmap(0, 1 << 20, 3, 0x22, -1, 0);
    c[0x3FFF0] = 0x52800540, c[0x3FFF1] = 0xd65f03c0;
    CHECK(mprotect(c, 1 << 20, 5) == 0);
    flush(c + 0x3FFF0);
    CHECK(((int (*)(void))(c + 0x3FFF0))() == 42);
    CHECK(mprotect(c + 0x8000, 0x10000, 3) == 0 && (c[0x8000] = 5) == 5 && mprotect(c + 0x8000, 0x10000, 5) == 0);
    CHECK(((int (*)(void))(c + 0x3FFF0))() == 42 && c[0x8000] == 5 && munmap(c, 1 << 20) == 0);
    step = "writable and executable is refused";
    CHECK(mmap(0, 0x1000, 7, 0x22, -1, 0) == (void*)-1 && *__errno() == 13);

    step = "MAP_FIXED over a reservation";
    p = mmap(0, 1 << 20, 0, 0x22, -1, 0);
    CHECK(mmap(p + 0x5000, 0x2000, 3, 0x32, -1, 0) == p + 0x5000);
    p[0x5000] = 1, p[0x6fff] = 2;
    CHECK(mmap(p + 0x5000, 0x2000, 3, 0x32, -1, 0) == p + 0x5000);
    CHECK(p[0x5000] == 0 && p[0x6fff] == 0);
    CHECK(munmap(p, 1 << 20) == 0);
}

// Random calls on pieces of one region, against a copy of what each should hold.
static void shuffle(void) {
    enum { PIECES = 256, PIECE = 0x3000 };  // 3 MB, out of step with granules
    static u8 want[PIECES], open[PIECES];
    step = "shuffled mmap, mprotect, madvise, munmap";
    u8* p = mmap(0, PIECES * PIECE, 0, 0x22, -1, 0);
    u32 seed = 12345;
    for (int i = 0; i < 1500; i++) {
        seed = seed * 1103515245 + 12345;
        int at = seed >> 16 & 255, n = 1 + (seed >> 24 & 31), op = seed >> 13 & 7, bad = 0;
        if (at + n > PIECES) n = PIECES - at;
        u8* a = p + at * PIECE;
        if (op < 3) bad |= mprotect(a, n * PIECE, 3) != 0;
        else if (op == 3) bad |= mprotect(a, n * PIECE, 0) != 0;
        else if (op == 4) bad |= madvise(a, n * PIECE, 4) != 0;
        else if (op == 5) bad |= munmap(a, n * PIECE) != 0 || mmap(a, n * PIECE, 0, 0x32, -1, 0) != a;
        else if (op == 6) bad |= mmap(a, n * PIECE, 3, 0x32, -1, 0) != a;
        for (int k = at; k < at + n; k++) {
            if (op < 7) open[k] = op < 3 || op == 6 || (op == 4 && open[k]);
            if (op >= 4 && op < 7) want[k] = 0;
            if (!open[k]) continue;
            bad |= p[k * PIECE] != want[k] || p[k * PIECE + PIECE - 1] != want[k] || p[k * PIECE + 0x1800];
            p[k * PIECE] = p[k * PIECE + PIECE - 1] = want[k] = (u8)(i + k);
        }
        CHECK(!bad);
        if (bad) break;
    }
    CHECK(munmap(p, PIECES * PIECE) == 0);
}

// Every register has to survive a page being backed underneath it.
static void registers(void) {
    step = "registers across a fault";
    u8* p = mmap(0, 1 << 20, 3, 0x22, -1, 0);
    u64 bad = 1;
    __asm__ volatile(
        "mov x9, #109\n mov x10, #110\n mov x15, #115\n mov x16, #116\n mov x17, #117\n mov x19, #119\n mov x27, #127\n"
        "mov x7, #107\n mov x8, #108\n mov x30, #130\n fmov d0, #1.5\n fmov d31, #2.5\n fmov d8, #3.5\n"
        "subs xzr, x9, #109\n"            // Z set
        "mov x1, #55\n str x1, [%1, #0x4000]\n"
        "cset x2, eq\n cmp x2, #1\n b.ne 1f\n"
        "cmp x9, #109\n b.ne 1f\n cmp x10, #110\n b.ne 1f\n cmp x15, #115\n b.ne 1f\n cmp x16, #116\n b.ne 1f\n"
        "cmp x17, #117\n b.ne 1f\n cmp x19, #119\n b.ne 1f\n cmp x27, #127\n b.ne 1f\n cmp x7, #107\n b.ne 1f\n"
        "cmp x8, #108\n b.ne 1f\n cmp x30, #130\n b.ne 1f\n"
        "fmov d1, #1.5\n fcmp d0, d1\n b.ne 1f\n fmov d1, #2.5\n fcmp d31, d1\n b.ne 1f\n fmov d1, #3.5\n fcmp d8, d1\n b.ne 1f\n"
        "ldr x1, [%1, #0x4000]\n cmp x1, #55\n b.ne 1f\n mov %0, #0\n 1:\n"
        : "+r"(bad) : "r"(p)
        : "x1", "x2", "x7", "x8", "x9", "x10", "x15", "x16", "x17", "x19", "x27", "x30", "d0", "d1", "d8", "d31", "cc", "memory");
    CHECK(!bad);
    munmap(p, 1 << 20);
}

// ---- syscalls
static long raw(long nr, long a, long b, long c) {
    register long x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c, x8 __asm__("x8") = nr;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory", "cc", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17");
    return x0;
}
// An emulator backs memory when it is mapped, so running out is an answer from
// mmap or mprotect, not a crash later; and it must leave nothing behind.
static void exhaustion(void) {
    step = "more memory than there is";
    CHECK(mmap(0, 256ul << 20, 3, 0x22, -1, 0) == (void*)-1 && *__errno() == 12);
    u8* p = mmap(0, 256ul << 20, 0, 0x22, -1, 0);
    CHECK(p != (u8*)-1);
    CHECK(mprotect(p, 256ul << 20, 3) == -1 && *__errno() == 12);
    CHECK(munmap(p, 256ul << 20) == 0);
    p = mmap(0, 16ul << 20, 3, 0x22, -1, 0);
    CHECK(p != (u8*)-1);
    p[0] = 1, p[(16ul << 20) - 1] = 2;
    CHECK(madvise(p, 16ul << 20, 4) == 0 && !p[0] && !p[(16ul << 20) - 1]);
    p[1 << 20] = 3;  // still there after DONTNEED
    CHECK(p[1 << 20] == 3 && munmap(p, 16ul << 20) == 0);
}

static void syscalls(int numbered) {
    step = "syscall()";
    long tid = syscall(178);
    CHECK(tid > 0);
    step = "svc #0";
    if (numbered == 2) return;  // it ends an emulator
    if (!numbered) {
        CHECK(raw(178, 0, 0, 0) == -38);
        CHECK(raw(172, 0, 0, 0) == -38);
        return;
    }
    CHECK(raw(178, 0, 0, 0) == tid);
    // What the engine does a minute after joining (dynarmic-design.md, 9.6).
    long fd = raw(56, -100, (long)"/proc/self/maps", 0);
    CHECK(fd >= 0);
    static char text[65536];
    long n = 0, r;
    while ((r = raw(63, fd, (long)text + n, sizeof text - 1 - n)) > 0) n += r;
    CHECK(r == 0 && strstr(text, "libengine.so"));
    CHECK(raw(62, fd, 0, 0) == 0);
    CHECK(raw(57, fd, 0, 0) == 0);
}

// ---- threads
static mutex_t m;
static cond_t cv;
static int turn, count, key, destroyed;
static u64 guards[4];
static void dtor(void* p) { __atomic_fetch_add(&destroyed, (int)(long)p, 5); }
static void* worker(void* a) {
    long id = (long)a;
    guards[id] = tls(5);
    pthread_setspecific(key, (void*)10);
    for (int i = 0; i < 200; i++) {
        pthread_mutex_lock(&m);
        while (turn != id) pthread_cond_wait(&cv, &m);
        count++;
        turn = (turn + 1) & 3;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&m);
    }
    volatile u8 deep[200000];
    for (int i = 0; i < 200000; i += 4096) deep[i] = (u8)i;
    return (void*)(id + 100 + deep[0]);
}
static u32 word;
static void* waker(void* a) {
    usleep(5000);
    __atomic_store_n(&word, 1, 5);
    syscall(98, &word, 129, 1, 0, 0, 0);
    return 0;
}
static void threads(void) {
    step = "threads and condvars";
    long t[4];
    CHECK(pthread_key_create(&key, dtor) == 0);
    for (long i = 0; i < 4; i++) CHECK(pthread_create(&t[i], 0, worker, (void*)i) == 0);
    for (long i = 0; i < 4; i++) {
        void* r;
        CHECK(pthread_join(t[i], &r) == 0 && r == (void*)(i + 100));
        CHECK(guards[i] == tls(5) && guards[i]);
    }
    CHECK(count == 800 && destroyed == 40);

    step = "timed wait";
    ts_t a, b;
    clock_gettime(0, &a);
    a.ns += 20000000;
    if (a.ns >= 1000000000) a.s++, a.ns -= 1000000000;
    pthread_mutex_lock(&m);
    CHECK(pthread_cond_timedwait(&cv, &m, &a) == 110);
    clock_gettime(0, &b);
    CHECK(b.s > a.s || (b.s == a.s && b.ns >= a.ns));
    CHECK(pthread_mutex_unlock(&m) == 0);

    step = "futex";
    CHECK(pthread_create(&t[0], 0, waker, 0) == 0);
    while (!__atomic_load_n(&word, 5)) syscall(98, &word, 128, 0, 0, 0, 0);
    CHECK(syscall(98, &word, 128, 0, 0, 0, 0) == -1 && *__errno() == 11);
    ts_t ms = {0, 3000000};
    CHECK(syscall(98, &word, 128, 1, &ms, 0, 0) == -1 && *__errno() == 110);
    pthread_join(t[0], 0);
}

// ---- descriptors
static int phdrs(void* i, size_t n, void* d) { ++*(int*)d; return 0; }
static void* writer(void* a) {
    usleep(5000);
    write((int)(long)a, "hello", 5);
    return 0;
}
static void descriptors(void) {
    step = "epoll over a pipe and an eventfd";
    int p[2], e = epoll_create1(0), ev = eventfd(0, 0x800);
    char buf[256];
    ep_t in = {1, 11}, out[4];
    CHECK(pipe(p) == 0 && fcntl(p[0], 4, 0x800) == 0 && e >= 0 && ev >= 0);
    CHECK(epoll_ctl(e, 1, p[0], &in) == 0);
    in.data = 22;
    CHECK(epoll_ctl(e, 1, ev, &in) == 0);
    CHECK(epoll_wait(e, out, 4, 0) == 0);
    CHECK(read(p[0], buf, 5) == -1 && *__errno() == 11);
    long t;
    pthread_create(&t, 0, writer, (void*)(long)p[1]);
    CHECK(epoll_wait(e, out, 4, 2000) == 1 && out[0].data == 11 && out[0].events == 1);
    CHECK(read(p[0], buf, 256) == 5 && buf[0] == 'h');
    u64 v = 3;
    CHECK(write(ev, &v, 8) == 8 && epoll_wait(e, out, 4, 0) == 1 && out[0].data == 22);
    v = 0;
    CHECK(read(ev, &v, 8) == 8 && v == 3 && epoll_wait(e, out, 4, 0) == 0);
    pthread_join(t, 0);
    close(p[1]);
    CHECK(read(p[0], buf, 5) == 0);
    close(p[0]), close(ev), close(e);

    step = "/proc and /sys";
    int fd = open("/proc/self/maps", 0);
    static char text[65536];
    long n = 0, r;
    while ((r = read(fd, text + n, sizeof text - 1 - n)) > 0) n += r;
    CHECK(r == 0 && strstr(text, "libengine.so") && strstr(text, "r-xp"));
    close(fd);
    fd = open("/proc/cpuinfo", 0);
    n = read(fd, text, sizeof text - 1);
    CHECK(n > 0);
    text[n > 0 ? n : 0] = 0;
    CHECK(strstr(text, "processor\t: 3") && !strstr(text, "processor\t: 4") && !strstr(text, "atomics"));
    close(fd);
    CHECK(open("/data/data/com.roblox.client/files/nothing", 0) == -1 && *__errno() == 2);

    step = "a file in the app's directory";
    fd = open("/data/data/com.roblox.client/files/x.txt", 0x242, 0600);
    CHECK(fd >= 0 && write(fd, "abc", 3) == 3 && lseek(fd, 0, 0) == 0);
    close(fd);
    fd = open("/data/data/com.roblox.client/files/x.txt", 0);
    CHECK(read(fd, buf, 256) == 3 && buf[2] == 'c');
    close(fd);
}

__attribute__((visibility("default"))) int engine_test(int numbered) {
    step = "loading";
    CHECK(ctor_ran == 1 && *relro_pointer == 7 && !bss[4999] && !nobody_has_this);
    CHECK(tls(5) != 0);
    CHECK(!(getauxval(16) & 0x100));  // no LSE on a Cortex-A57
    int n = 0;
    dl_iterate_phdr(phdrs, &n);
    CHECK(n == 1);
    memory();
    shuffle();
    registers();
    if (numbered == 2) exhaustion();
    syscalls(numbered);
    threads();
    descriptors();
    step = "2000 mappings";
    u8* a[64] = {0};
    for (int i = 0; i < 2000; i++) {
        size_t was = 100 + (i - 64) * 37, now = 100 + i * 37;
        if (a[i & 63]) CHECK(a[i & 63][was - 1] == (u8)(i - 64) && munmap(a[i & 63], was) == 0);
        a[i & 63] = mmap(0, now, 3, 0x22, -1, 0);
        CHECK(a[i & 63][now - 1] == 0);
        memset(a[i & 63], i, now);
    }
    for (int i = 0; i < 64; i++) CHECK(munmap(a[i], 100 + (1936 + ((i - 16) & 63)) * 37) == 0);
    step = "media";
    void* fm = AMediaFormat_new();
    int got = 0;
    AMediaFormat_setInt32(fm, AMEDIAFORMAT_KEY_WIDTH, 640), AMediaFormat_setInt32(fm, "width", 1280);
    AMediaFormat_setString(fm, "mime", "video/avc"), AMediaFormat_setFloat(fm, "f", 1.5f);
    CHECK((AMediaFormat_getInt32(fm, "width", &got) & 1) && got == 1280);
    CHECK(!(AMediaFormat_getInt32(fm, "mime", &got) & 1) && !(AMediaFormat_getInt32(fm, "none", &got) & 1));
    printf("    %s\n", AMediaFormat_toString(fm));
    CHECK(AMediaFormat_delete(fm) == 0 && !AMediaCodec_createDecoderByType("video/avc"));
    printf("    engine_test: %d failed\n", failed);
    return failed;
}

// ---- Java: slots of JNINativeInterface, from the JNI specification
#define J(env, slot, type) ((type)(*(void***)(env))[slot])
static int native_ran;
static void on_start(void* env, void* self, long h) { native_ran += h == 77; }
static const struct { const char *name, *sig; void* fn; } natives[] = {{"onStartNative", "(J)V", (void*)on_start}};

__attribute__((visibility("default"))) int JNI_OnLoad(void* vm, void* reserved) {
    step = "JNI_OnLoad";
    void* env = 0;
    CHECK(J(vm, 6, int (*)(void*, void**, int))(vm, &env, 0x10006) == 0 && env);
    CHECK(J(env, 4, int (*)(void*))(env) >= 0x10006);
    void* s = J(env, 167, void* (*)(void*, const char*))(env, "\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
    CHECK(s && J(env, 168, int (*)(void*, void*))(env, s) == 12);
    const char* c = J(env, 169, const char* (*)(void*, void*, u8*))(env, s, 0);
    CHECK(c && (u8)c[0] == 0xd0 && !c[12]);
    J(env, 170, void (*)(void*, void*, const char*))(env, s, c);
    void* cls = J(env, 6, void* (*)(void*, const char*))(env, "com/google/androidgamesdk/GameActivity");
    CHECK(cls);
    CHECK(J(env, 215, int (*)(void*, void*, const void*, int))(env, cls, natives, 1) == 0);
    void* ex = J(env, 6, void* (*)(void*, const char*))(env, "java/lang/RuntimeException");
    CHECK(ex && J(env, 14, int (*)(void*, void*, const char*))(env, ex, "thrown") == 0);  // a C++ throw and catch inside
    CHECK(J(env, 228, u8 (*)(void*))(env) == 1);
    J(env, 17, void (*)(void*))(env);
    CHECK(J(env, 228, u8 (*)(void*))(env) == 0);
    printf("    JNI_OnLoad: %d failed so far\n", failed);
    return 0x10006;
}

// The cookie jar as the engine keeps one: takes "name=value; ...", gives back
// Netscape records joined by "; ". It holds one host. See source/session.cpp.
static char jar_host[64], jar[512], told_user[32];
static void take(void* env, void* s, char* to, u64 n) {
    const char* c = J(env, 169, const char* (*)(void*, void*, u8*))(env, s, 0);
    u64 i = 0;
    for (; c[i] && i < n - 1; i++) to[i] = c[i];
    to[i] = 0;
    J(env, 170, void (*)(void*, void*, const char*))(env, s, c);
}
static int same(const char* a, const char* b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}
#define SETTING(n) __attribute__((visibility("default"))) void* Java_com_roblox_engine_jni_NativeSettingsInterface_##n
SETTING(nativeSetMultipleCookies)(void* env, void* cls, void* host, void* cookies) {
    take(env, host, jar_host, sizeof jar_host), take(env, cookies, jar, sizeof jar);
    return 0;
}
SETTING(nativeSetUserId)(void* env, void* cls, void* id) { return take(env, id, told_user, sizeof told_user), (void*)0; }
SETTING(nativeGetCookiesForDomain)(void* env, void* cls, void* host) {
    char want[64], out[1024];
    take(env, host, want, sizeof want);
    u64 n = 0;
#define PUT(s) for (const char* p = (s); *p; p++) out[n++] = *p
    if (same(want, jar_host)) {
        for (const char* c = jar; *c;) {
            PUT(n ? "; #HttpOnly_.roblox.com\tTRUE\t/\tFALSE\t0\t" : "#HttpOnly_.roblox.com\tTRUE\t/\tFALSE\t0\t");
            while (*c != '=') out[n++] = *c++;
            out[n++] = '\t', c++;
            while (*c && *c != ';') out[n++] = *c++;
            if (*c) c += 2;
        }
    }
    out[n] = 0;
    return J(env, 167, void* (*)(void*, const char*))(env, out);
}
static void notify(void* env, const char* kind, const char* data) {
    void* cls = J(env, 6, void* (*)(void*, const char*))(env, "com/roblox/engine/jni/NativeGLJavaInterface");
    void* m = J(env, 113, void* (*)(void*, void*, const char*, const char*))(env, cls, "onDataModelNotificationCallback",
                                                                             "(Ljava/lang/String;Ljava/lang/String;)V");
    void* a[2] = {J(env, 167, void* (*)(void*, const char*))(env, kind), J(env, 167, void* (*)(void*, const char*))(env, data)};
    CHECK(cls && m);
    if (cls && m) J(env, 143, void (*)(void*, void*, void*, void**))(env, cls, m, a);
}
// at 0: the player signs in. 1: another launch, after the restore. 2: signs
// out. 3: a launch after that.
__attribute__((visibility("default"))) void engine_session(void* vm, int at) {
    static const char pairs[] = ".ROBLOSECURITY=_|WARNING:-x=|_AB=; GuestData=UserID=-1";
    void* env = 0;
    step = "session";
    CHECK(J(vm, 6, int (*)(void*, void**, int))(vm, &env, 0x10006) == 0);
    if (at == 0) {
        for (u64 i = 0; i < sizeof pairs; i++) jar[i] = pairs[i];
        for (u64 i = 0; i < 12; i++) jar_host[i] = ".roblox.com"[i];
        notify(env, "DID_LOG_IN", "{\"x\":{\"userId\":5},\"username\":\"a\\\"\\u0416\",\"userId\":1234567890123,\"isUnder13\":false}");
    }
    if (at == 1) CHECK(same(jar, pairs) && same(jar_host, ".roblox.com") && same(told_user, "1234567890123"));
    if (at == 2) notify(env, "DID_LOG_OUT", ""), jar[0] = 0;  // and the engine empties its jar
    if (at == 3) CHECK(!told_user[0] && !jar[0]);
}

__attribute__((visibility("default"))) int engine_failed(void) { return failed + (native_ran != 1); }

__attribute__((visibility("default"))) void engine_null(void) { *(volatile int*)16 = 1; }
