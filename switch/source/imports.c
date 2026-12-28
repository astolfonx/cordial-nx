// Every name the engine imports, answered or left out.
//
// Three kinds: newlib's own function where both C libraries agree on every
// argument, a wrapper where they do not, and nothing. A name with no answer
// stops the engine when it is called, by name (elf_load.c), so leaving one out
// is safe and inventing one is not.
#define __LINUX_ERRNO_EXTENSIONS__
#define _GNU_SOURCE
#include "posix.h"
#include "guest_thread.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <getopt.h>
#include <locale.h>
#include <malloc.h>
#include <math.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

// -errno to -1 and errno, the way every libc call reports.
static int64_t R(int64_t r) {
    if (r >= 0) return r;
    *guest_errno() = (int)-r;
    return -1;
}
static int64_t unsupported(const char* what, int e) {
    logf_("%s: not available on Horizon", what);
    return R(-e);
}

// ---- stdio

static char g_sF[3][152];  // bionic's old FILE __sF[3]
static FILE *g_stdin, *g_stdout, *g_stderr;

static FILE* F(FILE* f) {
    ptrdiff_t d = (char*)f - g_sF[0];
    if (d < 0 || d >= (ptrdiff_t)sizeof g_sF) return f;
    return d < 152 ? stdin : d < 304 ? stdout : stderr;
}

static FILE* w_fopen(const char* path, const char* mode) {
    int fl = *mode == 'r' ? 0 : *mode == 'w' ? 1 | LO_CREAT | LO_TRUNC : *mode == 'a' ? 1 | LO_CREAT | LO_APPEND : -1;
    if (fl < 0) return R(-LE_INVAL), NULL;
    if (strchr(mode, '+')) fl = (fl & ~3) | 2;
    if (strchr(mode, 'x')) fl |= LO_EXCL;
    int fd = (int)R(k_open(path, fl, 0666));
    if (fd < 0) return NULL;
    char m[4] = {*mode, strchr(mode, '+') ? '+' : 0};
    FILE* f = fdopen(fd, m);
    if (!f) k_close(fd);
    return f;
}
static FILE* w_fdopen(int fd, const char* mode) {
    char m[4] = {*mode, strchr(mode, '+') ? '+' : 0};
    return fdopen(fd, m);
}
static int w_fclose(FILE* f) { return fclose(F(f)); }
static int w_fflush(FILE* f) { return fflush(f ? F(f) : NULL); }
static int w_feof(FILE* f) { return feof(F(f)); }
static int w_ferror(FILE* f) { return ferror(F(f)); }
static void w_clearerr(FILE* f) { clearerr(F(f)); }
static int w_fileno(FILE* f) { return fileno(F(f)); }
static char* w_fgets(char* s, int n, FILE* f) { return fgets(s, n, F(f)); }
static int w_fputc(int c, FILE* f) { return fputc(c, F(f)); }
static int w_fputs(const char* s, FILE* f) { return fputs(s, F(f)); }
static int w_getc(FILE* f) { return getc(F(f)); }
static int w_fgetc(FILE* f) { return fgetc(F(f)); }
static int w_ungetc(int c, FILE* f) { return ungetc(c, F(f)); }
static wint_t w_getwc(FILE* f) { return getwc(F(f)); }
static wint_t w_ungetwc(wint_t c, FILE* f) { return ungetwc(c, F(f)); }
static wint_t w_fputwc(wchar_t c, FILE* f) { return fputwc(c, F(f)); }
static int w_fseek(FILE* f, long o, int w) { return fseek(F(f), o, w); }
static long w_ftell(FILE* f) { return ftell(F(f)); }
static int w_setvbuf(FILE* f, char* b, int m, size_t n) { return setvbuf(F(f), b, m, n); }
static size_t w_fread(void* p, size_t s, size_t n, FILE* f) {
    vmem_touch(p, s * n);  // newlib hands a large read straight to the service
    return fread(p, s, n, F(f));
}
static size_t w_fwrite(const void* p, size_t s, size_t n, FILE* f) {
    vmem_touch(p, s * n);
    return fwrite(p, s, n, F(f));
}
static size_t w_fread_chk(void* p, size_t s, size_t n, FILE* f, size_t room) {
    if (s * n > room) fatal_("__fread_chk: %zu bytes into %zu", s * n, room);
    return w_fread(p, s, n, f);
}
static size_t w_fwrite_chk(const void* p, size_t s, size_t n, FILE* f, size_t room) {
    if (s * n > room) fatal_("__fwrite_chk: %zu bytes from %zu", s * n, room);
    return w_fwrite(p, s, n, f);
}
static int w_vfprintf(FILE* f, const char* fmt, va_list ap) { return vfprintf(F(f), fmt, ap); }
static int w_fprintf(FILE* f, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfprintf(F(f), fmt, ap);
    va_end(ap);
    return r;
}
static int w_fscanf(FILE* f, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vfscanf(F(f), fmt, ap);
    va_end(ap);
    return r;
}

// The engine frees what libc allocates for it with its own allocator, which
// would fault. Failure is the documented answer for no memory
// (native/foreign_alloc.cpp).
static int w_vasprintf(char** out, const char* fmt, va_list ap) {
    logf_("vasprintf(\"%.80s\") refused: the engine could not free it", fmt);
    *out = NULL;
    return (int)R(-LE_NOMEM);
}
static char* w_getcwd(char* p, size_t n) {
    if (!p) return R(-LE_NOMEM), NULL;
    return R(k_getcwd(p, n)) < 0 ? NULL : p;
}
static char* w_realpath(const char* path, char* out) {
    LinuxStat st;
    if (!out) return R(-LE_NOMEM), NULL;
    if (R(k_stat(path, &st)) < 0) return NULL;
    // No links here, so only the dots need resolving.
    char full[PATH_MAX];
    int n = *path == '/' ? snprintf(full, sizeof full, "%s", path) : snprintf(full, sizeof full, "/data/data/com.roblox.client/%s", path);
    if (n >= PATH_MAX) return R(-LE_NAMETOOLONG), NULL;
    size_t o = 0;
    char* save;
    for (char* p = strtok_r(full, "/", &save); p; p = strtok_r(NULL, "/", &save)) {
        if (!strcmp(p, ".")) continue;
        if (!strcmp(p, "..")) {
            while (o && out[--o] != '/') {}
            continue;
        }
        o += sprintf(out + o, "/%s", p);
    }
    if (!o) out[o++] = '/';
    out[o] = 0;
    return out;
}

// ---- files

static int w_open(const char* p, int f, int m) { return (int)R(k_open(p, f, m)); }
static int w_open_2(const char* p, int f) { return (int)R(k_open(p, f, 0)); }
static int w_close(int fd) { return (int)R(k_close(fd)); }
static ssize_t w_read(int fd, void* p, size_t n) { return R(k_read(fd, p, n)); }
static ssize_t w_write(int fd, const void* p, size_t n) { return R(k_write(fd, p, n)); }
static ssize_t w_read_chk(int fd, void* p, size_t n, size_t room) {
    if (n > room) fatal_("__read_chk: %zu bytes into %zu", n, room);
    return w_read(fd, p, n);
}
static ssize_t w_write_chk(int fd, const void* p, size_t n, size_t room) {
    if (n > room) fatal_("__write_chk: %zu bytes from %zu", n, room);
    return w_write(fd, p, n);
}
static ssize_t w_writev(int fd, const void* v, int n) { return R(k_writev(fd, v, n)); }
static ssize_t w_pread(int fd, void* p, size_t n, int64_t o) { return R(k_pread(fd, p, n, o)); }
static ssize_t w_pwrite(int fd, const void* p, size_t n, int64_t o) { return R(k_pwrite(fd, p, n, o)); }
static ssize_t w_pread_chk(int fd, void* p, size_t n, int64_t o, size_t room) {
    if (n > room) fatal_("__pread_chk: %zu bytes into %zu", n, room);
    return w_pread(fd, p, n, o);
}
static int64_t w_lseek(int fd, int64_t o, int w) { return R(k_lseek(fd, o, w)); }
static int w_stat(const char* p, void* st) { return (int)R(k_stat(p, st)); }
static int w_fstat(int fd, void* st) { return (int)R(k_fstat(fd, st)); }
static int w_access(const char* p, int m) { return (int)R(k_access(p, m)); }
static int w_unlink(const char* p) { return (int)R(k_unlink(p)); }
static int w_rmdir(const char* p) { return (int)R(k_rmdir(p)); }
static int w_mkdir(const char* p, int m) { return (int)R(k_mkdir(p, m)); }
static int w_rename(const char* a, const char* b) { return (int)R(k_rename(a, b)); }
static int w_remove(const char* p) {
    LinuxStat st;
    if (R(k_stat(p, &st)) < 0) return -1;
    return (st.mode & 0170000) == 0040000 ? w_rmdir(p) : w_unlink(p);
}
static int w_ftruncate(int fd, int64_t n) { return (int)R(k_ftruncate(fd, n)); }
static int w_fsync(int fd) { return (int)R(k_fsync(fd)); }
static ssize_t w_readlink(const char* p, char* o, size_t n) { return R(k_readlink(p, o, n)); }
static ssize_t w_readlink_chk(const char* p, char* o, size_t n, size_t room) { return w_readlink(p, o, n < room ? n : room); }
static int w_fcntl(int fd, int cmd, uint64_t arg) { return (int)R(k_fcntl(fd, cmd, arg)); }
static int w_ioctl(int fd, int req, void* arg) { return (int)R(k_ioctl(fd, (uint32_t)req, arg)); }
static int w_posix_fallocate(int fd, int64_t off, int64_t len) {
    LinuxStat st;
    int64_t r = k_fstat(fd, &st);
    if (!r && off + len > st.size) r = k_ftruncate(fd, off + len);
    return (int)-r;
}
// FAT keeps neither modes nor owners.
static int w_fchmod(int fd, unsigned m) { return (int)unsupported("fchmod", LE_PERM); }
static int w_fchown(int fd, unsigned u, unsigned g) { return (int)unsupported("fchown", LE_PERM); }
static int w_utimes(const char* p, const struct timeval* t) { return (int)unsupported("utimes", LE_PERM); }
static int w_statvfs(const char* p, void* out) {
    // bionic: bsize frsize blocks bfree bavail files ffree favail fsid flag namemax, all 64-bit
    struct statvfs v;
    if (statvfs(WITCHBREW_DIR, &v)) return -1;
    uint64_t* o = out;
    memset(o, 0, 112);
    o[0] = v.f_bsize, o[1] = v.f_frsize, o[2] = v.f_blocks, o[3] = v.f_bfree, o[4] = v.f_bavail, o[5] = v.f_files;
    o[6] = o[7] = v.f_ffree, o[10] = 255;
    return 0;
}

typedef struct {
    uint64_t ino;
    int64_t off;
    uint16_t reclen;
    uint8_t type;
    char name[256];
} BionicDirent;
typedef struct {
    DIR* d;
    BionicDirent e;
} GuestDir;

static GuestDir* w_opendir(const char* path) {
    char p[FS_MAX_PATH];
    if (!guest_path(path, p, sizeof p)) return R(-LE_NOENT), NULL;
    DIR* d = opendir(p);
    if (!d) return NULL;
    GuestDir* g = calloc(1, sizeof *g);
    if (!g) return closedir(d), R(-LE_NOMEM), NULL;
    g->d = d;
    return g;
}
static BionicDirent* w_readdir(GuestDir* g) {
    struct dirent* e = readdir(g->d);
    if (!e) return NULL;
    g->e.ino = e->d_ino;
    g->e.off++;
    g->e.reclen = sizeof g->e;
    g->e.type = e->d_type;
    size_t n = 0;  // undo guest_path's escapes
    for (const char* s = e->d_name; *s && n < 255; s++) {
        unsigned c;
        if (*s == '%' && sscanf(s + 1, "%2X", &c) == 1) {
            g->e.name[n++] = (char)c;
            s += 2;
        } else {
            g->e.name[n++] = *s;
        }
    }
    g->e.name[n] = 0;
    return &g->e;
}
static int w_closedir(GuestDir* g) {
    int r = closedir(g->d);
    free(g);
    return r;
}

// ---- waiting, sockets

static int w_eventfd(unsigned v, int f) { return (int)R(k_eventfd(v, f)); }
static int w_epoll_create1(int f) { return (int)R(k_epoll_create(f)); }
static int w_epoll_create(int n) { return n <= 0 ? (int)R(-LE_INVAL) : (int)R(k_epoll_create(0)); }
static int w_epoll_ctl(int e, int op, int fd, const void* v) { return (int)R(k_epoll_ctl(e, op, fd, v)); }
static int64_t ms(int t) { return t < 0 ? -1 : t * 1000000ll; }
static int w_epoll_wait(int e, void* v, int n, int t) { return (int)R(k_epoll_wait(e, v, n, ms(t))); }
static int w_poll(void* p, uint64_t n, int t) { return (int)R(k_poll(p, n, ms(t))); }
static int w_poll_chk(void* p, uint64_t n, int t, size_t room) {
    if (n * 8 > room) fatal_("__poll_chk: %llu entries in %zu bytes", (unsigned long long)n, room);
    return w_poll(p, n, t);
}
static int w_select(int n, void* r, void* w, void* e, struct timeval* t) { return (int)R(k_select(n, r, w, e, t)); }
static int w_timerfd_create(int c, int f) { return (int)R(k_timerfd_create(c, f)); }
static int w_timerfd_settime(int fd, int f, const void* v, void* o) { return (int)R(k_timerfd_settime(fd, f, v, o)); }
static int w_pipe(int* fd) { return (int)R(k_pipe(fd, 0)); }
static int w_socketpair(int d, int t, int p, int* fd) { return (int)R(k_socketpair(d, t, p, fd)); }
static int w_socket(int d, int t, int p) { return (int)R(k_socket(d, t, p)); }
static int w_bind(int fd, const void* a, uint32_t n) { return (int)R(k_bind(fd, a, n)); }
static int w_connect(int fd, const void* a, uint32_t n) { return (int)R(k_connect(fd, a, n)); }
static int w_listen(int fd, int n) { return (int)R(k_listen(fd, n)); }
static int w_accept(int fd, void* a, uint32_t* n) { return (int)R(k_accept4(fd, a, n, 0)); }
static int w_accept4(int fd, void* a, uint32_t* n, int f) { return (int)R(k_accept4(fd, a, n, f)); }
static int w_getsockname(int fd, void* a, uint32_t* n) { return (int)R(k_getsockname(fd, a, n)); }
static int w_getpeername(int fd, void* a, uint32_t* n) { return (int)R(k_getpeername(fd, a, n)); }
static ssize_t w_sendto(int fd, const void* p, size_t n, int f, const void* a, uint32_t l) { return R(k_sendto(fd, p, n, f, a, l)); }
static ssize_t w_sendto_chk(int fd, const void* p, size_t n, size_t room, int f, const void* a, uint32_t l) {
    if (n > room) fatal_("__sendto_chk: %zu bytes from %zu", n, room);
    return w_sendto(fd, p, n, f, a, l);
}
static ssize_t w_recvfrom(int fd, void* p, size_t n, int f, void* a, uint32_t* l) { return R(k_recvfrom(fd, p, n, f, a, l)); }
static ssize_t w_sendmsg(int fd, const void* m, int f) { return R(k_sendmsg(fd, m, f)); }
static ssize_t w_recvmsg(int fd, void* m, int f) { return R(k_recvmsg(fd, m, f)); }
static int w_sendmmsg(int fd, void* m, unsigned n, int f) { return (int)R(k_sendmmsg(fd, m, n, f)); }
static int w_recvmmsg(int fd, void* m, unsigned n, int f, struct timespec* t) { return (int)R(k_recvmmsg(fd, m, n, f, t)); }
static int w_setsockopt(int fd, int l, int o, const void* v, uint32_t n) { return (int)R(k_setsockopt(fd, l, o, v, n)); }
static int w_getsockopt(int fd, int l, int o, void* v, uint32_t* n) { return (int)R(k_getsockopt(fd, l, o, v, n)); }
static int w_shutdown(int fd, int h) { return (int)R(k_shutdown(fd, h)); }

static int w_getaddrinfo(const char* host, const char* port, const struct addrinfo* hints, struct addrinfo** out) {
    struct addrinfo h = {0};
    if (hints) {
        h.ai_flags = hints->ai_flags & (AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_NUMERICSERV);
        h.ai_family = hints->ai_family;
        h.ai_socktype = hints->ai_socktype;
        h.ai_protocol = hints->ai_protocol;
    }
    if (h.ai_family == 10) return EAI_FAMILY;
    h.ai_family = AF_INET;
    int r = getaddrinfo(host, port, &h, out);
    if (r) return r;
    // The structures agree but for BSD's length byte in front of the family.
    for (struct addrinfo* a = *out; a; a = a->ai_next)
        if (a->ai_addr) {
            uint8_t* b = (uint8_t*)a->ai_addr;
            b[0] = b[1];
            b[1] = 0;
        }
    return 0;
}
static int w_getnameinfo(const void* sa, uint32_t len, char* h, uint32_t hn, char* s, uint32_t sn, int f) {
    if (len < 16 || ((const uint8_t*)sa)[0] != 2) return EAI_FAMILY;
    uint8_t a[16];
    memcpy(a, sa, 16);
    a[1] = a[0];
    a[0] = 16;
    return getnameinfo((struct sockaddr*)a, 16, h, hn, s, sn, f);
}
static const char* w_inet_ntop(int f, const void* a, char* o, uint32_t n) { return inet_ntop(f == 10 ? AF_INET6 : f, a, o, n); }
static int w_inet_pton(int f, const char* s, void* o) { return inet_pton(f == 10 ? AF_INET6 : f, s, o); }
static unsigned w_if_nametoindex(const char* n) { return R(-6), 0; }  // ENXIO: the service names no interfaces
static char* w_if_indextoname(unsigned i, char* o) { return R(-6), NULL; }
static LinuxIov* w_cmsg_nxthdr(LinuxMsg* m, uint64_t* c) {
    uint8_t* next = (uint8_t*)c + ((c[0] + 7) & ~7ull);
    return next + 16 > (uint8_t*)m->control + m->controllen ? NULL : (LinuxIov*)next;
}
static void fd_check(int fd, size_t room) {
    if (fd < 0 || (size_t)fd >= room * 8) fatal_("FD_SET: descriptor %d outside the set", fd);
}
static void w_FD_SET_chk(int fd, uint64_t* s, size_t room) { fd_check(fd, room); s[fd / 64] |= 1ull << (fd % 64); }
static void w_FD_CLR_chk(int fd, uint64_t* s, size_t room) { fd_check(fd, room); s[fd / 64] &= ~(1ull << (fd % 64)); }
static int w_FD_ISSET_chk(int fd, const uint64_t* s, size_t room) { fd_check(fd, room); return s[fd / 64] >> (fd % 64) & 1; }

// ---- memory

static void* w_mmap(void* a, size_t n, int p, int f, int fd, int64_t o) { return (void*)R(vmem_mmap((uint64_t)a, n, p, f, fd, o)); }
static int w_munmap(void* a, size_t n) { return (int)R(vmem_munmap((uint64_t)a, n)); }
static int w_mprotect(void* a, size_t n, int p) { return (int)R(vmem_mprotect((uint64_t)a, n, p)); }
static int w_madvise(void* a, size_t n, int v) { return (int)R(vmem_madvise((uint64_t)a, n, v)); }
static void* w_mremap(void* a, size_t o, size_t n, int f) { return (void*)R(vmem_mremap((uint64_t)a, o, n, f)); }
static int w_msync(void* a, size_t n, int f) { return 0; }  // no mapping is shared with a file
static int w_mlock(const void* a, size_t n) { vmem_touch(a, n); return 0; }  // nothing is ever paged out

// ---- time. bionic's struct tm ends in tm_gmtoff and tm_zone, newlib's does not.

typedef struct {
    struct tm t;
    int64_t gmtoff;
    const char* zone;
} BionicTm;
_Static_assert(offsetof(BionicTm, gmtoff) == 40 && sizeof(BionicTm) == 56, "bionic struct tm");

static BionicTm* w_gmtime_r(const time_t* t, BionicTm* o) {
    if (!gmtime_r(t, &o->t)) return NULL;
    o->gmtoff = 0;
    o->zone = "UTC";
    return o;
}
static BionicTm* w_localtime_r(const time_t* t, BionicTm* o) {
    tzset();
    if (!localtime_r(t, &o->t)) return NULL;
    struct tm u;
    gmtime_r(t, &u);
    int days = o->t.tm_year != u.tm_year ? (o->t.tm_year > u.tm_year ? 1 : -1) : o->t.tm_yday - u.tm_yday;
    o->gmtoff = days * 86400 + (o->t.tm_hour - u.tm_hour) * 3600 + (o->t.tm_min - u.tm_min) * 60 + o->t.tm_sec - u.tm_sec;
    o->zone = tzname[o->t.tm_isdst > 0];
    return o;
}
static BionicTm* w_gmtime(const time_t* t) { static BionicTm o; return w_gmtime_r(t, &o); }
static BionicTm* w_localtime(const time_t* t) { static BionicTm o; return w_localtime_r(t, &o); }
static size_t w_strftime_l(char* o, size_t n, const char* f, const BionicTm* t, locale_t l) { return strftime(o, n, f, &t->t); }
static size_t w_strftime(char* o, size_t n, const char* f, const BionicTm* t) { return strftime(o, n, f, &t->t); }
static int w_clock_gettime(int c, struct timespec* t) { return guest_clock(c, t) ? 0 : (int)R(-LE_INVAL); }
static clock_t w_clock(void) { return (clock_t)-1; }  // C's "not available": no process-wide CPU time here
static int w_nanosleep(const struct timespec* t, struct timespec* left) {
    const uint64_t a[6] = {(uint64_t)t};
    return (int)R(guest_syscall(101, a));
}

// ---- process

static long w_sysconf(int n) {
    u64 v = 0;
    switch (n) {  // bionic's numbers
    case 6: return 100;
    case 11: return GUEST_FDS;
    case 38: return 1024;
    case 39: case 40: return 4096;
    case 72: return 1024;
    case 76: return 16384;
    case 96: return 4;
    case 97: return cores_allowed();
    case 98: svcGetInfo(&v, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); return (long)(v / 4096);
    case 99: {
        struct { int64_t up; uint64_t l[3], total, free, rest[8]; } s;
        guest_sysinfo(&s);
        return (long)(s.free / 4096);
    }
    case 100: return 200809;
    case 111: return 255;
    }
    logf_("sysconf(%d) is not answered", n);
    return R(-LE_INVAL);
}
static unsigned long w_getauxval(unsigned long t) {
    switch (t) {
    case 6: return 4096;
    case 16: return 0xFF;  // fp asimd evtstrm aes pmull sha1 sha2 crc32: ARMv8.0, no atomics
    case 17: return 100;
    case 26: return 0;
    }
    return R(-LE_NOENT), 0;
}
static int w_property(const char* name, char* out) {
    // crates/witchbrew-runtime/src/bionic/mod.rs, PROPERTIES.
    static const char* const t[][2] = {
        {"ro.build.version.sdk", "33"}, {"ro.build.version.release", "13"}, {"ro.product.model", "Witchbrew"},
        {"ro.product.manufacturer", "Witchbrew"}, {"ro.product.brand", "witchbrew"}, {"ro.product.device", "switch"},
        {"ro.product.name", "witchbrew"}, {"ro.hardware", "witchbrew"}, {"ro.board.platform", "witchbrew"},
        {"ro.product.cpu.abi", "arm64-v8a"}, {"ro.debuggable", "0"}, {"ro.secure", "1"},
    };
    *out = 0;
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (!strcmp(name, t[i][0])) return (int)strlen(strcpy(out, t[i][1]));
    return 0;
}
static int w_getpriority(int w, unsigned who) { return 0; }
static int w_setpriority(int w, unsigned who, int p) { return p ? (int)R(-LE_ACCES) : 0; }
static int w_sched_getscheduler(int p) { return 0; }
static int w_sched_setscheduler(int p, int policy, const int* v) { return policy ? (int)R(-LE_PERM) : 0; }
static int w_sched_getparam(int p, int* v) { return *v = 0; }
static int w_sched_prio(int policy) { return policy == 1 || policy == 2 ? (int)R(-LE_INVAL) : 0; }
static int w_sched_getcpu(void) { return (int)svcGetCurrentProcessorNumber(); }
static int w_sched_yield(void) { svcSleepThread(YieldType_WithCoreMigration); return 0; }
static int w_uid(void) { return 10000; }
static int w_zero(void) { return 0; }
static int w_getpwuid_r(unsigned u, void* pw, char* b, size_t n, void** out) { return *out = NULL, 0; }  // no such user
static int w_fork(void) { return (int)unsupported("fork", LE_NOSYS); }
static int w_system(const char* c) { return c ? (int)unsupported("system", LE_NOSYS) : 0; }  // 0: there is no shell
static int w_exec(const char* p, char* const a[]) { return (int)unsupported("exec", LE_ACCES); }
static int w_waitpid(int p, int* s, int o) { return (int)R(-10); }  // ECHILD
static long w_ptrace(int r) { return unsupported("ptrace", LE_PERM); }
static unsigned w_alarm(unsigned s) { if (s) logf_("alarm(%u): signals are not delivered here", s); return 0; }
static int w_tcattr(int fd) { return (int)R(-LE_NOTTY); }
static int w_getpagesize(void) { return 4096; }
static int w_prctl(int op, uint64_t a) { return (int)R(guest_prctl(op, a)); }
static long w_syscall(long nr, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) {
    const uint64_t v[6] = {a, b, c, d, e, f};
    return R(guest_syscall((uint64_t)nr, v));
}
static int w_random(void* p, size_t n) { return n > 256 ? (int)R(-LE_IO) : (k_random(p, n), 0); }
static void w_arc4random_buf(void* p, size_t n) { k_random(p, n); }

// Nothing delivers a signal here: a fault is reported by exception.c and ends
// the run. What was asked for is kept so that reading it back is true.
static struct { uint64_t w[4]; } g_actions[65];
static int w_sigaction(int s, const void* new, void* old) {  // bionic LP64: 32 bytes
    if (s < 1 || s > 64) return (int)R(-LE_INVAL);
    if (old) memcpy(old, &g_actions[s], 32);
    if (new) memcpy(&g_actions[s], new, 32);
    return 0;
}
static void* w_signal(int s, void* h) {
    if (s < 1 || s > 64) return (void*)R(-LE_INVAL);
    void* was = (void*)g_actions[s].w[1];
    g_actions[s].w[1] = (uint64_t)h;
    return was;
}
static int w_sigmask(int how, const uint64_t* set, uint64_t* old) { if (old) *old = 0; return 0; }
static int w_sigemptyset(uint64_t* s) { return *s = 0, 0; }
static int w_sigfillset(uint64_t* s) { return *s = ~0ull, 0; }
static int w_sigaltstack(const void* a, void* b) { return (int)unsupported("sigaltstack", LE_NOSYS); }
static int w_raise(int s) { fatal_("the engine raised signal %d on tid %d from %p", s, guest_tid(), __builtin_return_address(0)); }
static void w_abort(void) { fatal_("the engine called abort(). Called from %p", __builtin_return_address(0)); }
static void w_exit(int c) { fatal_("the engine called exit(%d)", c); }
static void w_stack_chk_fail(void) { fatal_("the engine found its stack overwritten"); }
static void w_assert(const char* f, int l, const char* m) { fatal_("%s:%d: assertion \"%s\" failed", f, l, m); }
static void w_assert2(const char* f, int l, const char* fn, const char* m) { fatal_("%s:%d: %s: assertion \"%s\" failed", f, l, fn, m); }
static void w_abort_message(const char* m) { logf_("abort message: %s", m); }

static size_t w_strlen_chk(const char* s, size_t room) {
    size_t n = strlen(s);
    if (n >= room) fatal_("__strlen_chk: %zu in %zu", n, room);
    return n;
}
static char* w_strchr_chk(const char* s, int c, size_t room) { return strchr(s, c); }
static char* w_strncpy_chk2(char* d, const char* s, size_t n, size_t dn, size_t sn) {
    if (n > dn) fatal_("__strncpy_chk2: %zu into %zu", n, dn);
    return strncpy(d, s, n);
}
static size_t w_mb_cur_max(void) { return MB_CUR_MAX; }

static char* w_strerror(int e) { return strerror(newlib_errno(e)); }
static char* w_gnu_strerror_r(int e, char* o, size_t n) { snprintf(o, n, "%s", w_strerror(e)); return o; }
static int w_strerror_r(int e, char* o, size_t n) { return snprintf(o, n, "%s", w_strerror(e)) >= (int)n ? LE_RANGE : 0; }

// ---- log

static int w_log_write(int p, const char* tag, const char* m) { logf_("%s: %s", tag ? tag : "", m ? m : ""); return 1; }
static int w_log_buf_write(int b, int p, const char* tag, const char* m) { return w_log_write(p, tag, m); }
static int w_log_print(int p, const char* tag, const char* fmt, ...) {
    char s[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    return w_log_write(p, tag, s);
}
static void w_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
    char s[1024] = "";
    va_list ap;
    va_start(ap, fmt);
    if (fmt) vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    fatal_("%s: assertion \"%s\" failed: %s", tag ? tag : "", cond ? cond : "", s);
}
static void w_syslog(int p, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logv_(fmt, ap);
    va_end(ap);
}
static void w_nothing(void) {}

// ---- the dynamic linker

static __thread char g_dlerror[160];
static __thread bool g_dlfailed;
static char g_system;  // the handle of everything imports.c answers

static void* w_dlopen(const char* name, int flags) {
    static const char* const ours[] = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libEGL.so",
                                       "libGLESv2.so", "libGLESv3.so", "libOpenSLES.so", "libmediandk.so"};
    if (!name) return &g_system;
    const char* base = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    Module* m = module_named(base);
    if (m) return m;
    for (size_t i = 0; i < sizeof ours / sizeof *ours; i++)
        if (!strcmp(base, ours[i])) return &g_system;
    snprintf(g_dlerror, sizeof g_dlerror, "dlopen failed: library \"%s\" not found", name);
    g_dlfailed = true;
    logf_("%s", g_dlerror);
    return NULL;
}
static void* w_dlsym(void* h, const char* name) {
    bool any = !h || h == &g_system || h == (void*)-1;  // RTLD_DEFAULT is 0 on LP64
    void* p = any ? import_lookup(name) : module_symbol(h, name);
    if (!p) {
        snprintf(g_dlerror, sizeof g_dlerror, "undefined symbol: %s", name);
        g_dlfailed = true;
        logf_("dlsym(%s): not found", name);
    }
    return p;
}
static char* w_dlerror(void) {
    if (!g_dlfailed) return NULL;
    g_dlfailed = false;
    return g_dlerror;
}
static int w_dladdr(uint64_t addr, void** info) {  // Dl_info: file, base, name, address
    Module* m = module_at(addr);
    if (!m) return 0;
    uint64_t at = 0;
    info[0] = (void*)module_shown(m);
    info[1] = (void*)module_base(m);
    info[2] = (void*)module_nearest(m, addr, &at);
    info[3] = info[2] ? (void*)at : NULL;
    return 1;
}

// ---- the table

typedef struct {
    const char* name;
    const void* p;
} Import;

#define N(f) {#f, (const void*)(f)}          // newlib's own
#define W(f) {#f, (const void*)(w_##f)}      // a wrapper of the same name
#define G(f) {"pthread_" #f, (const void*)(g_pthread_##f)}
#define A(name, f) {name, (const void*)(f)}  // anything else

int __cxa_atexit(void (*)(void*), void*, void*);
void __cxa_finalize(void*);
void* __memcpy_chk(void*, const void*, size_t, size_t);
void* __memmove_chk(void*, const void*, size_t, size_t);
void* __memset_chk(void*, int, size_t, size_t);
char* __strcat_chk(char*, const char*, size_t);
char* __strcpy_chk(char*, const char*, size_t);
char* __strncpy_chk(char*, const char*, size_t, size_t);
int __vsnprintf_chk(char*, size_t, int, size_t, const char*, va_list);
int __vsprintf_chk(char*, int, size_t, const char*, va_list);
static int w_finitef(float v) { return isfinite(v); }

static const Import g_table[] = {
    // Same in both.
    N(acos), N(acosf), N(asin), N(asinf), N(atan), N(atan2), N(atan2f), N(atanf), N(cbrt), N(cbrtf), N(cos), N(cosf),
    N(cosh), N(coshf), N(erfcf), N(erff), N(exp), N(exp2), N(exp2f), N(expf), N(expm1), N(fmal), N(fmod), N(fmodf),
    N(frexp), N(frexpf), N(hypotf), N(ilogb), N(ldexp), N(ldexpf), N(llround), N(llroundf), N(llroundl), N(log), N(log10), N(log10f),
    N(log2), N(log2f), N(logf), N(lround), N(lroundf), N(modf), N(modff), N(nan), N(nextafter), N(nextafterf), N(pow), N(powf), N(powl),
    N(remainderf), N(remquof), N(round), N(roundl), N(scalbn), N(sin), N(sincos), N(sincosf), N(sinf), N(sinh), N(sinhf), N(tan), N(tanf),
    N(tanh), N(tanhf), W(finitef),
    N(atof), N(atoi), N(atol), N(atoll), N(bsearch), N(difftime), N(ldiv), N(qsort), N(rand), N(random), N(srand),
    N(strtod), N(strtof), N(strtol), N(strtold_l), N(strtoll), N(strtoll_l), N(strtoul), N(strtoull), N(strtoull_l),
    N(memchr), N(memcmp), N(memcpy), N(memmove), N(memrchr), N(memset), N(strcasecmp), N(strcat), N(strchr), N(strcmp),
    N(strcoll_l), N(strcpy), N(strcspn), N(strlen), N(strncasecmp), N(strncat), N(strncmp), N(strncpy), N(strnlen),
    N(strpbrk), N(strrchr), N(strspn), N(strstr), N(strxfrm_l),
    N(__memcpy_chk), N(__memmove_chk), N(__memset_chk), N(__strcat_chk), N(__strcpy_chk), N(__strncpy_chk),
    N(__vsnprintf_chk), N(__vsprintf_chk),
    N(isspace), N(tolower), N(btowc), N(iswalpha_l), N(iswblank_l), N(iswcntrl_l), N(iswdigit_l), N(iswlower_l),
    N(iswprint_l), N(iswpunct_l), N(iswspace_l), N(iswupper_l), N(iswxdigit_l), N(towlower_l), N(towupper_l),
    N(mbrlen), N(mbrtowc), N(mbsnrtowcs), N(mbsrtowcs), N(mbtowc), N(wcrtomb), N(wcscoll_l), N(wcslen), N(wcsnrtombs),
    N(wcsxfrm_l), N(wctob), N(wmemchr), N(wmemcmp), N(freelocale), N(localeconv), N(newlocale), N(uselocale),
    N(printf), N(puts), N(snprintf), N(sscanf), N(vprintf), N(vsnprintf), N(vsscanf),
    N(getenv), N(getopt_long), N(gettimeofday), N(mktime), N(time), N(tzset), N(usleep), N(gai_strerror),
    N(gethostbyname), N(gethostname), N(freeaddrinfo), N(getpid), N(mallinfo), N(setjmp), N(longjmp), N(__cxa_atexit),
    N(__cxa_finalize),
    // Wrapped.
    A("__errno", guest_errno), W(fopen), W(fdopen), W(fclose), W(fflush), W(feof), W(ferror), W(clearerr), W(fileno),
    W(fgets), W(fputc), W(fputs), W(getc), W(fgetc), W(ungetc), W(getwc), W(ungetwc), W(fputwc), W(fseek), A("fseeko", w_fseek),
    W(ftell), A("ftello", w_ftell), W(setvbuf), W(fread), W(fwrite), A("__fread_chk", w_fread_chk),
    A("__fwrite_chk", w_fwrite_chk), W(vfprintf), W(fprintf), W(fscanf), W(vasprintf), W(getcwd), W(realpath),
    W(open), A("__open_2", w_open_2), W(close), W(read), W(write), A("__read_chk", w_read_chk), A("__write_chk", w_write_chk),
    W(writev), W(pread), A("__pread_chk", w_pread_chk), A("pread64", w_pread), W(pwrite), W(lseek), W(stat), A("lstat", w_stat), W(fstat), W(access),
    W(unlink), W(rmdir), W(mkdir), W(rename), W(remove), W(ftruncate), W(fsync), W(readlink),
    A("__readlink_chk", w_readlink_chk), W(fcntl), W(ioctl), W(posix_fallocate), W(fchmod), W(fchown), W(utimes),
    A("utime", w_utimes), W(statvfs), W(opendir), W(readdir), W(closedir),
    W(eventfd), W(epoll_create), W(epoll_create1), W(epoll_ctl), W(epoll_wait), W(poll), A("__poll_chk", w_poll_chk),
    W(select), W(timerfd_create), W(timerfd_settime), W(pipe), W(socketpair), W(socket), W(bind), W(connect), W(listen),
    W(accept), W(accept4), W(getsockname), W(getpeername), W(sendto), A("__sendto_chk", w_sendto_chk), W(recvfrom),
    W(sendmsg), W(recvmsg), W(sendmmsg), W(recvmmsg), W(setsockopt), W(getsockopt), W(shutdown), W(getaddrinfo),
    W(getnameinfo), W(inet_ntop), W(inet_pton), W(if_nametoindex), W(if_indextoname), A("__cmsg_nxthdr", w_cmsg_nxthdr),
    A("__FD_SET_chk", w_FD_SET_chk), A("__FD_CLR_chk", w_FD_CLR_chk), A("__FD_ISSET_chk", w_FD_ISSET_chk),
    W(mmap), W(munmap), W(mprotect), W(madvise), W(mremap), W(msync), W(mlock),
    W(gmtime), W(gmtime_r), W(localtime), W(localtime_r), W(strftime), W(strftime_l), W(clock_gettime), W(clock), W(nanosleep),
    W(sysconf), W(getauxval), A("__system_property_get", w_property), W(getpriority), W(setpriority), W(sched_getscheduler),
    W(sched_setscheduler), W(sched_getparam), A("sched_get_priority_max", w_sched_prio), A("sched_get_priority_min", w_sched_prio),
    W(sched_getcpu), W(sched_yield), A("getuid", w_uid), A("geteuid", w_uid), A("getgid", w_uid), A("getppid", w_zero),
    A("gettid", guest_tid), W(getpwuid_r), W(fork), A("execv", w_exec), A("execve", w_exec), W(system), W(waitpid), W(ptrace), W(alarm),
    A("tcgetattr", w_tcattr), A("tcsetattr", w_tcattr), W(getpagesize), W(prctl), W(syscall), A("sysinfo", guest_sysinfo),
    A("uname", guest_uname), A("getentropy", w_random), W(arc4random_buf),
    W(sigaction), W(signal), A("pthread_sigmask", w_sigmask), W(sigemptyset), W(sigfillset), W(sigaltstack), W(raise),
    W(abort), W(exit), A("_exit", w_exit), A("_Exit", w_exit), A("__stack_chk_fail", w_stack_chk_fail), A("__assert2", w_assert2), A("__assert", w_assert),
    A("android_set_abort_message", w_abort_message), A("__strlen_chk", w_strlen_chk), A("__strchr_chk", w_strchr_chk),
    A("__strncpy_chk2", w_strncpy_chk2), A("__ctype_get_mb_cur_max", w_mb_cur_max), W(strerror), W(strerror_r),
    A("__gnu_strerror_r", w_gnu_strerror_r), A("__register_atfork", w_zero),
    A("__android_log_write", w_log_write), A("__android_log_buf_write", w_log_buf_write), A("__android_log_print", w_log_print),
    A("__android_log_assert", w_log_assert), W(syslog), A("openlog", w_nothing), A("closelog", w_nothing),
    W(dlopen), W(dlsym), W(dlerror), W(dladdr), A("dlclose", w_zero), A("dl_iterate_phdr", module_iterate_phdr),
    // Threads.
    G(attr_destroy), G(attr_getstack), G(attr_init), G(attr_setdetachstate), G(attr_setschedparam), G(attr_setstacksize),
    G(cond_broadcast), G(cond_destroy), G(cond_init), G(cond_signal), G(cond_timedwait), G(cond_wait), G(condattr_destroy),
    G(condattr_init), G(condattr_setclock), G(create), G(detach), G(equal), G(exit), G(getattr_np), G(getschedparam),
    G(getspecific), G(join), G(key_create), G(key_delete), G(kill), G(mutex_destroy), G(mutex_init), G(mutex_lock),
    G(mutex_trylock), G(mutex_unlock), G(mutexattr_destroy), G(mutexattr_init), G(mutexattr_settype), G(once),
    G(rwlock_destroy), G(rwlock_init), G(rwlock_rdlock), G(rwlock_unlock), G(rwlock_wrlock), G(self), G(setname_np),
    G(setschedparam), G(setspecific), A("sem_destroy", g_sem_destroy), A("sem_init", g_sem_init), A("sem_post", g_sem_post),
    A("sem_wait", g_sem_wait), A("__cxa_thread_atexit_impl", g_cxa_thread_atexit_impl),
    // Data.
    A("__sF", g_sF), A("stdin", &g_stdin), A("stdout", &g_stdout), A("stderr", &g_stderr), A("environ", &environ),
    A("__stack_chk_guard", &guest_stack_chk_guard), A("optarg", &optarg), A("optind", &optind), A("timezone", &_timezone),
    A("daylight", &_daylight), A("tzname", &_tzname), A("in6addr_any", &in6addr_any), A("in6addr_loopback", &in6addr_loopback),
};

int import_count(void) { return sizeof g_table / sizeof *g_table; }

void* import_lookup(const char* name) {
    if (!g_stdout) {
        g_stdin = stdin;
        g_stdout = stdout;
        g_stderr = stderr;
    }
    for (size_t i = 0; i < sizeof g_table / sizeof *g_table; i++)
        if (!strcmp(g_table[i].name, name)) return (void*)g_table[i].p;
    return android_lookup(name);
}
