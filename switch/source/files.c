#define __LINUX_ERRNO_EXTENSIONS__  // newlib hides a few numbers without it
// The engine's file system: Android's paths on the SD card, and the /proc,
// /sys and /dev files it reads, answered from what the console reports.
#define _GNU_SOURCE
#include "posix.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define PROC_MAGIC 0x9fa0
#define SYSFS_MAGIC 0x62656572
#define ENGINE_DIR "/data/app/com.roblox.client/lib/arm64"

// newlib shares Linux's numbers up to ERANGE and none reliably after.
static const struct { uint8_t newlib, linux_; } g_errno[] = {
    {EDEADLK, 35},
    {ENAMETOOLONG, 36},
    {ENOLCK, 37},
    {ENOSYS, 38},
    {ENOTEMPTY, 39},
    {ELOOP, 40},
    {ENOMSG, 42},
    {EIDRM, 43},
    {ENOSTR, 60},
    {ENODATA, 61},
    {ETIME, 62},
    {ENOSR, 63},
    {ENOLINK, 67},
    {EPROTO, 71},
    {EMULTIHOP, 72},
    {EBADMSG, 74},
    {EOVERFLOW, 75},
    {EILSEQ, 84},
    {EUSERS, 87},
    {ENOTSOCK, 88},
    {EDESTADDRREQ, 89},
    {EMSGSIZE, 90},
    {EPROTOTYPE, 91},
    {ENOPROTOOPT, 92},
    {EPROTONOSUPPORT, 93},
    {ESOCKTNOSUPPORT, 94},
    {EOPNOTSUPP, 95},
    {EPFNOSUPPORT, 96},
    {EAFNOSUPPORT, 97},
    {EADDRINUSE, 98},
    {EADDRNOTAVAIL, 99},
    {ENETDOWN, 100},
    {ENETUNREACH, 101},
    {ENETRESET, 102},
    {ECONNABORTED, 103},
    {ECONNRESET, 104},
    {ENOBUFS, 105},
    {EISCONN, 106},
    {ENOTCONN, 107},
    {ESHUTDOWN, 108},
    {ETOOMANYREFS, 109},
    {ETIMEDOUT, 110},
    {ECONNREFUSED, 111},
    {EHOSTDOWN, 112},
    {EHOSTUNREACH, 113},
    {EALREADY, 114},
    {EINPROGRESS, 115},
    {ESTALE, 116},
    {EDQUOT, 122},
    {ENOMEDIUM, 123},
    {ECANCELED, 125},
    {EOWNERDEAD, 130},
    {ENOTRECOVERABLE, 131},
    {ENOTSUP, 95},
};

int linux_errno(int e) {
    if (e <= 34) return e;
    for (size_t i = 0; i < sizeof g_errno / sizeof *g_errno; i++)
        if (g_errno[i].newlib == e) return g_errno[i].linux_;
    return LE_IO;
}

int newlib_errno(int e) {
    if (e <= 34) return e;
    for (size_t i = 0; i < sizeof g_errno / sizeof *g_errno; i++)
        if (g_errno[i].linux_ == e) return g_errno[i].newlib;
    return EIO;
}

int64_t k_result(int64_t r) {
    if (r != -1) return r;
    int e = errno;
    errno = 0;
    return -(e ? linux_errno(e) : LE_IO);
}

// ---- paths

static const struct { const char *android, *sd; } g_roots[] = {
    {ENGINE_DIR, WITCHBREW_DIR "/lib"},
    {"/data/data/com.roblox.client/assets", WITCHBREW_DIR "/assets"},
    {"/data/data/com.roblox.client", WITCHBREW_DIR "/data"},
    {"/data/user/0/com.roblox.client", WITCHBREW_DIR "/data"},
    {"/data/local/tmp", WITCHBREW_DIR "/tmp"},
    {"/tmp", WITCHBREW_DIR "/tmp"},
    {"/storage/emulated/0", WITCHBREW_DIR "/sdcard"},
    {"/sdcard", WITCHBREW_DIR "/sdcard"},
    {"/system", WITCHBREW_DIR "/system"},
};

bool guest_path(const char* path, char* out, size_t len) {
    if (!path || !*path) return false;
    size_t n = 0;
    if (!strncmp(path, "sdmc:/", 6)) {
        n = snprintf(out, len, "sdmc:");
        path += 5;
    } else if (*path != '/') {
        n = snprintf(out, len, WITCHBREW_DIR "/data/");
    } else {
        size_t i = 0, k = 0;
        for (; i < sizeof g_roots / sizeof *g_roots; i++) {
            k = strlen(g_roots[i].android);
            if (!strncmp(path, g_roots[i].android, k) && (!path[k] || path[k] == '/')) break;
        }
        if (i < sizeof g_roots / sizeof *g_roots) {
            n = snprintf(out, len, "%s", g_roots[i].sd);
            path += k;
        } else {
            n = snprintf(out, len, WITCHBREW_DIR "/root");  // kept apart, so it can be seen
        }
    }
    // FAT forbids these in a name; Linux does not.
    for (; *path; path++) {
        if (n + 4 > len) return false;
        if (strchr(":*?\"<>|%", *path) || (uint8_t)*path < 32) n += snprintf(out + n, len - n, "%%%02X", (uint8_t)*path);
        else if (*path == '/' && n && out[n - 1] == '/') continue;
        else out[n++] = *path;
    }
    while (n > 6 && out[n - 1] == '/') n--;
    if (n >= len) return false;
    out[n] = 0;
    return true;
}

void guest_visible_path(const char* sd, char* out, size_t len) {
    if (!strncmp(sd, WITCHBREW_DIR "/lib/", sizeof WITCHBREW_DIR + 4)) snprintf(out, len, ENGINE_DIR "/%s", sd + sizeof WITCHBREW_DIR + 4);
    else snprintf(out, len, "%s", sd);
}

// ---- answers for /proc and /sys

int cores_allowed(void) {
    u64 mask = 0;
    if (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !mask) return 1;
    return __builtin_popcountll(mask & 0xF);
}

static void map_line(FILE* f, uint64_t a, uint64_t b, int prot, const char* name) {
    int n = fprintf(f, "%llx-%llx %c%c%cp 00000000 00:00 0", (unsigned long long)a, (unsigned long long)b,
                    prot & 1 ? 'r' : '-', prot & 2 ? 'w' : '-', prot & 4 ? 'x' : '-');
    if (name && *name) fprintf(f, "%*s%s", n < 73 ? 73 - n : 1, "", name);
    fputc('\n', f);
}

char* proc_maps(size_t* len) {
    extern char __start__[] __attribute__((visibility("hidden")));
    char* text = NULL;
    size_t size = 0;
    FILE* f = open_memstream(&text, &size);
    if (!f) return NULL;
    uint64_t self = (uint64_t)__start__, a = 0;
    for (;;) {
        uint64_t end;
        int prot;
        bool mapped;
        if (vmem_query(a, &end, &prot, &mapped)) {
            // A reservation, backed or not: Linux shows both alike.
            if (mapped) map_line(f, a, end, prot, NULL);
            a = end;
            continue;
        }
        MemoryInfo mi;
        u32 pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, a))) break;
        end = mi.addr + mi.size;
        uint64_t next = vmem_next(a);
        if (next < end) end = next;
        uint32_t type = mi.type & 0xFF;
        if (type != MemType_Unmapped && type != MemType_Reserved) {
            Module* m = module_at(a);
            char shown[256] = "";
            if (m) guest_visible_path(module_path(m), shown, sizeof shown);
            else if (type == MemType_Heap) snprintf(shown, sizeof shown, "[heap]");
            else if (type == MemType_MappedMemory) snprintf(shown, sizeof shown, "[anon:stack]");
            else if (a <= self && self < end) snprintf(shown, sizeof shown, "witchbrew.nro");
            map_line(f, a, end, (int)(mi.perm & 7), shown);
        }
        if (end <= a) break;  // the last block runs to the end of the space
        a = end;
    }
    fclose(f);
    *len = size;
    return text;
}

static char* cpuinfo(size_t* len) {
    char* text = NULL;
    size_t size = 0;
    FILE* f = open_memstream(&text, &size);
    if (!f) return NULL;
    // Tegra X1: four Cortex-A57 r1p1. ARMv8.0, so no atomics; the engine
    // checks for them (docs/vr/dynarmic-design.md).
    for (int i = 0; i < 4; i++)
        fprintf(f,
                "processor\t: %d\nBogoMIPS\t: 38.40\nFeatures\t: fp asimd evtstrm aes pmull sha1 sha2 crc32\n"
                "CPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x1\nCPU part\t: 0xd07\nCPU revision\t: 1\n\n", i);
    fprintf(f, "Hardware\t: Tegra X1\n");
    fclose(f);
    *len = size;
    return text;
}

static char* meminfo(size_t* len) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    // libnx gives the whole heap to malloc at start, so what the kernel calls
    // used is not. What malloc has not handed out is what is free.
    extern char *fake_heap_start, *fake_heap_end;
    void* top = sbrk(0);
    uint64_t left = (uint64_t)(fake_heap_end - (char*)top);
    char* text = NULL;
    int n = asprintf(&text, "MemTotal:       %8llu kB\nMemFree:        %8llu kB\nMemAvailable:   %8llu kB\n",
                     (unsigned long long)(total >> 10), (unsigned long long)((total - used + left) >> 10),
                     (unsigned long long)((total - used + left) >> 10));
    *len = n > 0 ? n : 0;
    return n > 0 ? text : NULL;
}

static char* status(size_t* len) {
    u64 debugged = 0;
    svcGetInfo(&debugged, InfoType_DebuggerAttached, INVALID_HANDLE, 0);
    char* text = NULL;
    int n = asprintf(&text, "Name:\tcom.roblox.client\nState:\tR (running)\nTgid:\t%d\nPid:\t%d\nPPid:\t0\nTracerPid:\t%d\n", getpid(),
                     getpid(), debugged ? 1 : 0);
    *len = n > 0 ? n : 0;
    return n > 0 ? text : NULL;
}

// The fd, or 0 when `path` is an ordinary one.
static int64_t open_special(const char* path, int flags) {
    bool proc = !strncmp(path, "/proc/", 6), sys = !strncmp(path, "/sys/", 5), dev = !strncmp(path, "/dev/", 5);
    if (!proc && !sys && !dev) return 0;
    if (dev) {
        if (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")) return fd_open_random();
        if (!strcmp(path, "/dev/null")) return fd_open_null();
        logf_("open %s: not here", path);
        return -LE_NOENT;
    }
    if ((flags & 3) != 0) return -LE_ACCES;
    char pid[32];
    snprintf(pid, sizeof pid, "/proc/%d/", getpid());
    const char* own = !strncmp(path, "/proc/self/", 11) ? path + 11 : !strncmp(path, pid, strlen(pid)) ? path + strlen(pid) : "";
    char* text = NULL;
    size_t len = 0;
    if (!strcmp(own, "maps")) text = proc_maps(&len);
    else if (!strcmp(own, "status")) text = status(&len);
    else if (!strcmp(own, "cmdline")) text = strdup("com.roblox.client"), len = 18;
    else if (!strcmp(path, "/proc/cpuinfo")) text = cpuinfo(&len);
    else if (!strcmp(path, "/proc/meminfo")) text = meminfo(&len);
    // What vmem.c does. The engine's mimalloc opens a gigabyte at once unless it
    // reads 2, "never", which is so where memory is backed when it is mapped.
    else if (!strcmp(path, "/proc/sys/vm/overcommit_memory")) text = strdup(EMULATOR ? "2\n" : "1\n"), len = 2;
    else if (!strncmp(path, "/sys/devices/system/cpu/", 24)) {
        const char* p = path + 24;
        if (!strcmp(p, "possible") || !strcmp(p, "present") || !strcmp(p, "online")) text = strdup("0-3\n");
        else if (!strncmp(p, "cpu", 3) && p[3] >= '0' && p[3] <= '3' && !strncmp(p + 4, "/cpufreq/", 9)) {
            // 1020 MHz is what an application runs at (INFERRED: from public
            // documentation, not read back).
            if (!strcmp(p + 13, "cpuinfo_max_freq") || !strcmp(p + 13, "scaling_max_freq") || !strcmp(p + 13, "cpuinfo_min_freq"))
                text = strdup("1020000\n");
        }
        if (text) len = strlen(text);
    }
    if (!text) {
        logf_("open %s: not here", path);
        return -LE_NOENT;
    }
    return fd_open_content(text, len, proc ? PROC_MAGIC : SYSFS_MAGIC);
}

// ---- calls

static void make_parents(char* p) {
    for (char* s = strchr(p, '/'); s && (s = strchr(s + 1, '/'));) {
        *s = 0;
        mkdir(p, 0777);
        *s = '/';
    }
    errno = 0;
}

int64_t k_open(const char* path, int flags, int mode) {
    if (!path) return -LE_FAULT;
    int64_t special = open_special(path, flags);
    if (special) return special;
    char p[FS_MAX_PATH];
    if (!guest_path(path, p, sizeof p)) return *path ? -LE_NAMETOOLONG : -LE_NOENT;
    struct stat st;
    bool there = !stat(p, &st);
    errno = 0;
    if (there && S_ISDIR(st.st_mode)) {
        // Linux opens a directory; this file system has no descriptor for one.
        if (flags & 3) return -21;
        logf_("open %s: opening a directory is not implemented", path);
        return -LE_ACCES;
    }
    if (there && (flags & LO_DIRECTORY)) return -LE_NOTDIR;
    int f = flags & 3;
    if (flags & LO_APPEND) f |= O_APPEND;
    if (flags & LO_CREAT) f |= O_CREAT;
    if (flags & LO_TRUNC) f |= O_TRUNC;
    if (flags & LO_EXCL) f |= O_EXCL;
    int64_t fd = k_result(open(p, f, mode));
    if (fd < 0) return fd;
    if (fd >= GUEST_FDS) {
        close((int)fd);
        return -LE_MFILE;
    }
    fd_set_flags((int)fd, flags);
    return fd;
}

static void stat_out(const struct stat* s, LinuxStat* o) {
    memset(o, 0, sizeof *o);
    o->dev = 1;
    o->ino = s->st_ino;
    o->mode = s->st_mode;  // S_IF* and permissions are the same numbers
    o->nlink = s->st_nlink ? s->st_nlink : 1;
    o->uid = o->gid = 10000;
    o->size = s->st_size;
    o->blksize = 4096;
    o->blocks = (s->st_size + 511) / 512;
    o->atime = s->st_atime;
    o->mtime = s->st_mtime;
    o->ctime = s->st_ctime;
}

int64_t k_stat(const char* path, LinuxStat* out) {
    if (!path) return -LE_FAULT;
    int64_t fd = open_special(path, 0);
    if (fd < 0) return fd;
    if (fd > 0) {
        int64_t r = k_fstat((int)fd, out);
        k_close((int)fd);
        return r;
    }
    char p[FS_MAX_PATH];
    struct stat st;
    if (!guest_path(path, p, sizeof p)) return *path ? -LE_NAMETOOLONG : -LE_NOENT;
    int64_t r = k_result(stat(p, &st));
    if (!r) stat_out(&st, out);
    return r;
}

int64_t k_fstat(int fd, LinuxStat* out) {
    if (fd_is_socket(fd)) {
        memset(out, 0, sizeof *out);
        out->mode = 0140777;
        out->nlink = 1;
        return 0;
    }
    struct stat st;
    int64_t r = k_result(fstat(fd, &st));
    if (!r) stat_out(&st, out);
    return r;
}

int64_t k_lseek(int fd, int64_t off, int whence) {
    if (whence < 0 || whence > 2) return -LE_INVAL;
    return k_result(lseek(fd, off, whence));
}

// There is no positioned read here, so the two halves are kept together. A
// plain read() on the same descriptor from another thread can still slip in.
static Mutex g_positioned;
int64_t k_pread(int fd, void* p, size_t n, int64_t off) {
    mutexLock(&g_positioned);
    int64_t was = k_lseek(fd, 0, 1), r = was < 0 ? was : k_lseek(fd, off, 0);
    if (r >= 0) {
        r = k_read(fd, p, n);
        k_lseek(fd, was, 0);
    }
    mutexUnlock(&g_positioned);
    return r;
}
int64_t k_pwrite(int fd, const void* p, size_t n, int64_t off) {
    mutexLock(&g_positioned);
    int64_t was = k_lseek(fd, 0, 1), r = was < 0 ? was : k_lseek(fd, off, 0);
    if (r >= 0) {
        r = k_write(fd, p, n);
        k_lseek(fd, was, 0);
    }
    mutexUnlock(&g_positioned);
    return r;
}

#define WITH_PATH(p, path) \
    char p[FS_MAX_PATH]; \
    if (!path) return -LE_FAULT; \
    if (!guest_path(path, p, sizeof p)) return *path ? -LE_NAMETOOLONG : -LE_NOENT

int64_t k_unlink(const char* path) {
    WITH_PATH(p, path);
    return k_result(unlink(p));
}
int64_t k_rmdir(const char* path) {
    WITH_PATH(p, path);
    return k_result(rmdir(p));
}
int64_t k_mkdir(const char* path, int mode) {
    WITH_PATH(p, path);
    struct stat st;
    if (!stat(p, &st)) return -LE_EXIST;
    errno = 0;
    return k_result(mkdir(p, mode));
}
int64_t k_rename(const char* from, const char* to) {
    WITH_PATH(a, from);
    WITH_PATH(b, to);
    struct stat st;
    if (stat(a, &st)) return k_result(-1);
    // Horizon's rename refuses an existing target where POSIX replaces it. Not
    // atomic: losing power in between loses the old file, not the new one.
    if (strcmp(a, b) && S_ISREG(st.st_mode) && !stat(b, &st) && S_ISREG(st.st_mode)) unlink(b);
    errno = 0;
    return k_result(rename(a, b));
}
int64_t k_access(const char* path, int mode) {
    LinuxStat st;
    int64_t r = k_stat(path, &st);
    if (!r && (mode & 1) && (st.mode & 0170000) == 0100000) return -LE_ACCES;  // nothing here can be executed
    return r;
}
int64_t k_ftruncate(int fd, int64_t len) { return k_result(ftruncate(fd, len)); }
int64_t k_fsync(int fd) { return k_result(fsync(fd)); }
int64_t k_getcwd(char* out, size_t len) {
    static const char cwd[] = "/data/data/com.roblox.client";
    if (len < sizeof cwd) return -LE_RANGE;
    memcpy(out, cwd, sizeof cwd);
    return sizeof cwd;
}
int64_t k_readlink(const char* path, char* out, size_t len) {
    int fd;
    char tail;
    if (sscanf(path, "/proc/self/fd/%d%c", &fd, &tail) == 1) logf_("readlink %s is not implemented", path);
    LinuxStat st;
    (void)out, (void)len;
    int64_t r = k_stat(path, &st);
    return r ? r : -LE_INVAL;  // it exists and is no link
}

typedef struct {
    int64_t type, bsize;
    uint64_t blocks, bfree, bavail, files, ffree;
    int32_t fsid[2];
    int64_t namelen, frsize, flags, spare[4];
} LinuxStatfs;
_Static_assert(sizeof(LinuxStatfs) == 120, "asm-generic/statfs.h");

static int64_t statfs_sd(LinuxStatfs* o) {
    struct statvfs v;
    int64_t r = k_result(statvfs(WITCHBREW_DIR, &v));
    if (r) return r;
    memset(o, 0, sizeof *o);
    o->type = 0x4d44;
    o->bsize = v.f_bsize;
    o->frsize = v.f_frsize;
    o->blocks = v.f_blocks;
    o->bfree = v.f_bfree;
    o->bavail = v.f_bavail;
    o->files = v.f_files;
    o->ffree = v.f_ffree;
    o->namelen = 255;
    return 0;
}

static int64_t statfs_special(LinuxStatfs* o, uint32_t magic) {
    memset(o, 0, sizeof *o);
    o->type = magic;
    o->bsize = o->frsize = 4096;
    o->namelen = 255;
    return 0;
}

int64_t k_statfs(const char* path, void* out) {
    if (!strncmp(path, "/proc", 5)) return statfs_special(out, PROC_MAGIC);
    if (!strncmp(path, "/sys/", 5)) return statfs_special(out, SYSFS_MAGIC);
    return statfs_sd(out);
}
int64_t k_fstatfs(int fd, void* out) {
    uint32_t m = fd_fs_magic(fd);
    if (m) return statfs_special(out, m);
    if (fd_is_virtual(fd)) return -LE_NOSYS;
    return statfs_sd(out);
}

int64_t k_random(void* p, size_t n) {
    if (n > INT32_MAX) n = INT32_MAX;
    vmem_touch(p, n);
    static Mutex lock;
    static int csrng;  // 1 open, -1 not granted
    mutexLock(&lock);
    if (!csrng) csrng = R_SUCCEEDED(csrngInitialize()) ? 1 : -1;
    mutexUnlock(&lock);
    if (csrng > 0 && R_SUCCEEDED(csrngGetRandomBytes(p, n))) return n;
    randomGet(p, n);  // ChaCha, seeded by the kernel
    return n;
}

static void copy_file(const char* from, const char* to) {
    FILE* f = fopen(from, "rb");
    if (!f) return logf_("%s is missing", from);
    FILE* t = fopen(to, "wb");
    char buf[8192];
    bool ok = t;
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, f));) ok = fwrite(buf, 1, n, t) == n;
    if (t && fclose(t)) ok = false;
    fclose(f);
    if (!ok) logf_("could not write %s", to);
}

// The engine throws on a missing NotoSansCJK-Regular.ttc. The console's own
// shared fonts stand in for Android's.
static void write_fonts(void) {
    static const struct { PlSharedFontType type; const char* name; } want[] = {
        {PlSharedFontType_Standard, "NotoSansCJK-Regular.ttc"},  {PlSharedFontType_Standard, "Roboto-Regular.ttf"},
        {PlSharedFontType_Standard, "DroidSans.ttf"},           {PlSharedFontType_ChineseSimplified, "DroidSansFallback.ttf"},
    };
    bool open = false;
    for (size_t i = 0; i < sizeof want / sizeof *want; i++) {
        char p[FS_MAX_PATH];
        struct stat s;
        snprintf(p, sizeof p, WITCHBREW_DIR "/system/fonts/%s", want[i].name);
        if (!stat(p, &s) && s.st_size) continue;
        if (!open && R_FAILED(plInitialize(PlServiceType_User))) return logf_("no shared fonts");
        open = true;
        PlFontData d;
        if (R_FAILED(plGetSharedFontByType(&d, want[i].type))) continue;
        FILE* f = fopen(p, "wb");
        if (!f) continue;
        bool ok = fwrite(d.address, 1, d.size, f) == d.size;
        if (fclose(f) || !ok) remove(p), logf_("could not write %s", p);
    }
    if (open) plExit();
}

void files_make_dirs(void) {
    for (size_t i = 0; i < sizeof g_roots / sizeof *g_roots; i++) {
        char p[FS_MAX_PATH];
        snprintf(p, sizeof p, "%s/", g_roots[i].sd);
        make_parents(p);
    }
    // bin/load/configure.rs, create_directory_tree
    static const char* const tree[] = {
        "files/exe", "cache/ContentProvider_2", "cache/rbx-storage", "cache/sounds", "external", "shared_prefs", "rbx-storage", "exe",
        "appData/LocalStorage", "appData/rbx-storage", "appData/ClientSettings", "files/appData/LocalStorage",
        "files/appData/OTAPatchBackups", "files/appData/rbx-storage", "sdcard/Android/data/com.roblox.client/files",
        "sdcard/Android/data/com.roblox.client/cache",
    };
    for (size_t i = 0; i < sizeof tree / sizeof *tree; i++) {
        char p[FS_MAX_PATH];
        snprintf(p, sizeof p, WITCHBREW_DIR "/data/%s/", tree[i]);
        make_parents(p);
    }
    // The engine's curl reads its trust store from here, not from the assets.
    copy_file(WITCHBREW_DIR "/assets/ssl/cacert.pem", WITCHBREW_DIR "/data/exe/cacert.pem");
    copy_file(WITCHBREW_DIR "/assets/ssl/cacert.pem", WITCHBREW_DIR "/data/files/exe/cacert.pem");
    char fonts[] = WITCHBREW_DIR "/system/fonts/";
    make_parents(fonts);
    write_fonts();
}
