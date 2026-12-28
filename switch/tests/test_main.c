// Loads tests/engine.c the way source/main.c loads the engine. Runs under
// horizon.py, which has no services: SVC 0x7E stands in for the SD card.
#include "../source/posix.h"
#include "../source/session.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/iosupport.h>
#include <sys/stat.h>

static int64_t host(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    register uint64_t x0 __asm__("x0") = op, x1 __asm__("x1") = a, x2 __asm__("x2") = b, x3 __asm__("x3") = c;
    __asm__ volatile("svc 0x7E" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) : "memory", "cc", "x4", "x5", "x6", "x7", "x8", "x9",
                     "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17");
    return (int64_t)x0;
}
static const char* strip(const char* p) {
    const char* c = p;
    while (*c && *c != ':') c++;
    c = *c ? c + 1 : p;
    while (*c == '/') c++;
    return c;
}
static ssize_t res(struct _reent* r, int64_t v) {
    if (v >= 0) return v;
    r->_errno = (int)-v;
    return -1;
}
static int sd_open(struct _reent* r, void* f, const char* p, int flags, int mode) {
    int l = (flags & O_ACCMODE) | (flags & O_CREAT ? 0100 : 0) | (flags & O_TRUNC ? 01000 : 0) | (flags & O_APPEND ? 02000 : 0);
    return *(int*)f = (int)res(r, host(0, (uint64_t)strip(p), l, 0));
}
static int sd_close(struct _reent* r, void* f) { return (int)res(r, host(3, *(int*)f, 0, 0)); }
static ssize_t sd_write(struct _reent* r, void* f, const char* p, size_t n) { return res(r, host(2, *(int*)f, (uint64_t)p, n)); }
static ssize_t sd_read(struct _reent* r, void* f, char* p, size_t n) { return res(r, host(1, *(int*)f, (uint64_t)p, n)); }
static off_t sd_seek(struct _reent* r, void* f, off_t o, int w) { return res(r, host(4, *(int*)f, o, w)); }
static int sd_fstat(struct _reent* r, void* f, struct stat* s) {
    int64_t n = host(5, *(int*)f, 0, 0);
    if (n < 0) return (int)res(r, n);
    *s = (struct stat){.st_mode = S_IFREG | 0666, .st_size = n, .st_nlink = 1};
    return 0;
}
static int sd_mkdir(struct _reent* r, const char* p, int m) { r->_errno = EEXIST; return -1; }
static int sd_unlink(struct _reent* r, const char* p) { return (int)res(r, host(7, (uint64_t)strip(p), 0, 0)); }
static int sd_rename(struct _reent* r, const char* a, const char* b) { return (int)res(r, host(8, (uint64_t)strip(a), (uint64_t)strip(b), 0)); }
static const devoptab_t sd = {.name = "sdmc", .structSize = sizeof(int), .open_r = sd_open, .close_r = sd_close, .write_r = sd_write,
                              .read_r = sd_read, .seek_r = sd_seek, .fstat_r = sd_fstat, .mkdir_r = sd_mkdir,
                              .unlink_r = sd_unlink, .rename_r = sd_rename};

static ssize_t out_write(struct _reent* r, void* f, const char* p, size_t n) {
    svcOutputDebugString(p, n);
    return n;
}
static const devoptab_t out = {.name = "con", .write_r = out_write};

void __appInit(void) {
    devoptab_list[STD_OUT] = &out;
    AddDevice(&sd);
    setDefaultDevice(FindDevice("sdmc:"));
}
void __appExit(void) {}

#ifdef WITCHBREW_EMULATOR
// libnx's socket calls, replaced at link time (--wrap) by queues that behave as
// Eden's do. There is no service in horizon.py to ask.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
static struct { char data[16]; size_t len; int port; } g_out[4], g_in[4];
static int g_outs, g_ins, g_taken, g_room = 4, g_bad;
static uint32_t g_ms;
#define EXPECT(x) do { if (!(x)) { g_bad++; logf_("FAILED sockets: line %d: %s", __LINE__, #x); } } while (0)

ssize_t __wrap_sendto(int fd, const void* p, size_t n, int flags, const struct sockaddr* a, socklen_t len) {
    EXPECT(flags == 0);  // Eden ignores them
    if (g_outs == g_room) return errno = EAGAIN, -1;
    memcpy(g_out[g_outs].data, p, n);
    g_out[g_outs].len = n;
    g_out[g_outs++].port = a ? ntohs(((const struct sockaddr_in*)a)->sin_port) : 0;
    return n;
}
ssize_t __wrap_recvfrom(int fd, void* p, size_t n, int flags, struct sockaddr* a, socklen_t* len) {
    EXPECT(!(flags & ~MSG_DONTWAIT));
    if (g_taken == g_ins) {
        EXPECT(flags & MSG_DONTWAIT);  // or it would wait for ever
        return errno = EAGAIN, -1;
    }
    if (n > g_in[g_taken].len) n = g_in[g_taken].len;
    memcpy(p, g_in[g_taken].data, n);
    *(struct sockaddr_in*)a = (struct sockaddr_in){.sin_len = 16, .sin_family = AF_INET, .sin_port = htons(g_in[g_taken++].port)};
    *len = 16;
    return n;
}
int __wrap_poll(struct pollfd* p, nfds_t n, int ms) { return g_outs < g_room; }
int __wrap_setsockopt(int fd, int level, int opt, const void* v, socklen_t len) {
    EXPECT(len == 4);
    memcpy(&g_ms, v, 4);
    return 0;
}

static int sockets(void) {
    const uint8_t to[16] = {2, 0, 0x1F, 0x90, 127, 0, 0, 1};  // Linux's sockaddr_in, port 8080
    LinuxIov three[3] = {{(void*)"ab", 2}, {NULL, 0}, {(void*)"cde", 3}}, one = {(void*)"xyz", 3};
    LinuxMsg msg = {.name = (void*)to, .namelen = 16, .iov = three, .iovlen = 3};
    EXPECT(k_sendmsg(3, &msg, 0x4000) == 5 && g_outs == 1);  // MSG_NOSIGNAL
    EXPECT(g_out[0].len == 5 && !memcmp(g_out[0].data, "abcde", 5) && g_out[0].port == 8080);
    LinuxMmsg many[4] = {{.hdr = msg}, {.hdr = {.iov = &one, .iovlen = 1}}, {.hdr = msg}, {.hdr = msg}};
    g_room = 3;
    EXPECT(k_sendmmsg(3, many, 4, 0) == 2 && many[0].len == 5 && many[1].len == 3 && g_out[2].port == 0);
    EXPECT(k_sendto(3, "q", 1, 0x40, NULL, 0) == -11 && g_outs == 3);  // MSG_DONTWAIT

    memcpy(g_in[0].data, "hello", 5), g_in[0].len = 5, g_in[0].port = 1;
    memcpy(g_in[1].data, "hi", 2), g_in[1].len = 2, g_in[1].port = 2;
    memcpy(g_in[2].data, "last", 4), g_in[2].len = 4, g_in[2].port = 3;
    g_ins = 2;
    char a[4][2] = {{0}}, b[4][8] = {{0}};
    uint8_t from[4][16];
    LinuxIov v[4][2];
    LinuxMmsg in[4] = {{{0}}};
    for (int i = 0; i < 4; i++) {
        v[i][0] = (LinuxIov){a[i], 2}, v[i][1] = (LinuxIov){b[i], 8};
        in[i].hdr = (LinuxMsg){.name = from[i], .namelen = 16, .iov = v[i], .iovlen = 2};
    }
    EXPECT(k_recvfrom(3, b[3], 8, 2, NULL, NULL) == -95 && !g_taken);  // MSG_PEEK
    EXPECT(k_recvmmsg(3, in, 4, 0x10000, NULL) == 2 && in[0].len == 5 && in[1].len == 2);  // MSG_WAITFORONE
    EXPECT(!memcmp(a[0], "he", 2) && !memcmp(b[0], "llo", 4) && !memcmp(a[1], "hi", 2) && !b[1][0]);
    EXPECT(from[1][0] == 2 && from[1][1] == 0 && from[1][3] == 2 && in[1].hdr.namelen == 16);
    EXPECT(k_recvmsg(3, &in[0].hdr, 0x40) == -11);
    g_ins = 3;
    EXPECT(k_recvmsg(3, &in[0].hdr, 0x40) == 4 && !memcmp(b[0], "st", 2));

    struct timeval tv = {1, 500000};
    EXPECT(k_setsockopt(3, 1, 20, &tv, sizeof tv) == 0 && g_ms == 1500);
    int on = 1;
    EXPECT(k_setsockopt(3, 1, 15, &on, 4) == -92);  // SO_REUSEPORT
    logf_("sockets for an emulator: %d failed", g_bad);
    return g_bad;
}
#endif

static void* plain(const char* name) { return import_lookup(name); }

int main(int argc, char** argv) {
    log_open();
    vmem_init();
    fd_init();
    guest_attach();
    Module* e = module_load(WITCHBREW_DIR "/lib/libengine.so", plain);
    if (!e) host(6, 99, 0, 0);
    module_run_constructors(e);
    char mode[8] = "";
    FILE* f = fopen(WITCHBREW_DIR "/mode", "r");
    if (f) fgets(mode, sizeof mode, f), fclose(f);
    if (mode[0] == 'n') ((void (*)(void))module_symbol(e, "engine_null"))();
    int bad = mode[0] == 'j' ? 0 : ((int (*)(int))module_symbol(e, "engine_test"))(mode[0] == 'x' ? 1 : EMULATOR ? 2 : 0);
#ifdef WITCHBREW_EMULATOR
    bad += sockets();
#endif
    if (mode[0] == 'j') {
        // Witchbrew's own Java side, and a native it calls back into the engine.
        extern int witchbrew_game_activity_lifecycle(long, const char*, char*, size_t);
        extern int cxx_throws(void);
        int cxx = cxx_throws();
        logf_("C++ exceptions: %d", cxx);
        if (cxx) host(6, 96, 0, 0);
        char err[256] = "";
        void* vm = jni_create_vm();
        if (!vm) host(6, 98, 0, 0);
        int v = jni_call_onload(module_symbol(e, "JNI_OnLoad"), err, sizeof err);
        logf_("JNI_OnLoad: %#x %s", v, err);
        int r = witchbrew_game_activity_lifecycle(77, "onStartNative", err, sizeof err);
        logf_("onStartNative: %d %s", r, err);
        r = witchbrew_game_activity_lifecycle(77, "noSuchNative", err, sizeof err);
        logf_("noSuchNative: %d %s", r, err);
        // Mode j0 signs in, j1 is the next launch and signs out, j2 the one after.
        int at = mode[1] - '0';
        session_open();
        session_restore(e);
        void (*say)(void*, int) = module_symbol(e, "engine_session");
        if (at) say(vm, at == 1 ? 1 : 3);
        if (at < 2) say(vm, at ? 2 : 0);
        session_save(e);
        host(6, v == 0x10006 ? ((int (*)(void))module_symbol(e, "engine_failed"))() : 97, 0, 0);
    }
    uint64_t reserved, committed;
    vmem_stats(&reserved, &committed);
    logf_("left reserved %llu KB, backed %llu KB", (unsigned long long)reserved >> 10, (unsigned long long)committed >> 10);
    if (committed) bad++;
    host(6, bad, 0, 0);
}
