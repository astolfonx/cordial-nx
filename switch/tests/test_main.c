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

static void* plain(const char* name) { return import_lookup(name); }

int main(int argc, char** argv) {
    log_open();
    vmem_init();
    fd_init();
    guest_attach();
    Module* e = module_load(CORDIAL_DIR "/lib/libengine.so", plain);
    if (!e) host(6, 99, 0, 0);
    module_run_constructors(e);
    char mode[8] = "";
    FILE* f = fopen(CORDIAL_DIR "/mode", "r");
    if (f) fgets(mode, sizeof mode, f), fclose(f);
    if (mode[0] == 'n') ((void (*)(void))module_symbol(e, "engine_null"))();
    int bad = mode[0] == 'j' ? 0 : ((int (*)(int))module_symbol(e, "engine_test"))(mode[0] == 'x');
    if (mode[0] == 'j') {
        // Cordial's own Java side, and a native it calls back into the engine.
        extern int cordial_game_activity_lifecycle(long, const char*, char*, size_t);
        extern int cxx_throws(void);
        int cxx = cxx_throws();
        logf_("C++ exceptions: %d", cxx);
        if (cxx) host(6, 96, 0, 0);
        char err[256] = "";
        void* vm = jni_create_vm();
        if (!vm) host(6, 98, 0, 0);
        int v = jni_call_onload(module_symbol(e, "JNI_OnLoad"), err, sizeof err);
        logf_("JNI_OnLoad: %#x %s", v, err);
        int r = cordial_game_activity_lifecycle(77, "onStartNative", err, sizeof err);
        logf_("onStartNative: %d %s", r, err);
        r = cordial_game_activity_lifecycle(77, "noSuchNative", err, sizeof err);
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
