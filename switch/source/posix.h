// Linux's file, socket and event calls over newlib and libnx. Every k_*
// returns what the Linux arm64 kernel would, errors as -errno.
#pragma once
#include "witchbrew.h"
#include <sys/types.h>
#include <time.h>

enum {
    LE_PERM = 1, LE_NOENT = 2, LE_INTR = 4, LE_IO = 5, LE_BADF = 9, LE_AGAIN = 11, LE_NOMEM = 12, LE_ACCES = 13,
    LE_FAULT = 14, LE_EXIST = 17, LE_NOTDIR = 20, LE_INVAL = 22, LE_MFILE = 24, LE_NOTTY = 25, LE_PIPE = 32,
    LE_RANGE = 34, LE_NAMETOOLONG = 36, LE_NOSYS = 38, LE_NOPROTOOPT = 92, LE_AFNOSUPPORT = 97, LE_TIMEDOUT = 110,
};
enum { LO_CREAT = 0x40, LO_EXCL = 0x80, LO_TRUNC = 0x200, LO_APPEND = 0x400, LO_NONBLOCK = 0x800, LO_DIRECTORY = 0x4000, LO_CLOEXEC = 0x80000 };

#define GUEST_FDS 1024

typedef struct {
    uint64_t dev, ino;
    uint32_t mode, nlink, uid, gid;
    uint64_t rdev, pad1;
    int64_t size;
    int32_t blksize, pad2;
    int64_t blocks;
    int64_t atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
    uint32_t unused[2];
} LinuxStat;
_Static_assert(sizeof(LinuxStat) == 128, "asm-generic/stat.h");

typedef struct {
    int32_t fd;
    int16_t events, revents;
} LinuxPoll;
typedef struct {
    uint32_t events, pad;  // not packed on arm64
    uint64_t data;
} LinuxEpollEvent;
typedef struct {
    void* base;
    size_t len;
} LinuxIov;
typedef struct {
    void* name;
    uint32_t namelen, pad0;
    LinuxIov* iov;
    size_t iovlen;
    void* control;
    size_t controllen;
    int32_t flags, pad1;
} LinuxMsg;
typedef struct {
    LinuxMsg hdr;
    uint32_t len, pad;
} LinuxMmsg;
_Static_assert(sizeof(LinuxMmsg) == 64, "mmsghdr");

// ---- guest_fd.c
void fd_init(void);
bool fd_is_virtual(int fd);
bool fd_is_socket(int fd);
void fd_ready_again(int fd, int events);  // re-arms edge-triggered watches
void fd_set_flags(int fd, int linux_flags);
int fd_get_flags(int fd);
int fd_open_content(char* data, size_t len, uint32_t fs_magic);  // takes `data`
int fd_open_random(void);
int fd_open_null(void);
uint32_t fd_fs_magic(int fd);
int64_t k_read(int fd, void* p, size_t n);
int64_t k_write(int fd, const void* p, size_t n);
int64_t k_readv(int fd, const LinuxIov* v, int n);
int64_t k_writev(int fd, const LinuxIov* v, int n);
int64_t k_close(int fd);
int64_t k_eventfd(unsigned initial, int flags);
int64_t k_timerfd_create(int clock, int flags);
int64_t k_timerfd_settime(int fd, int flags, const struct timespec now[2], struct timespec old[2]);
int64_t k_pipe(int fd[2], int flags);
int64_t k_socketpair(int domain, int type, int protocol, int fd[2]);
int64_t k_epoll_create(int flags);
int64_t k_epoll_ctl(int ep, int op, int fd, const LinuxEpollEvent* ev);
int64_t k_epoll_wait(int ep, LinuxEpollEvent* out, int max, int64_t timeout_ns);
int64_t k_poll(LinuxPoll* p, uint64_t n, int64_t timeout_ns);
int64_t k_select(int n, uint64_t* r, uint64_t* w, uint64_t* e, struct timeval* tv);
int64_t k_fcntl(int fd, int cmd, uint64_t arg);
int64_t k_ioctl(int fd, uint64_t req, void* arg);

// ---- files.c
int64_t k_result(int64_t r);  // newlib's -1 and errno to -errno
int newlib_errno(int linux_errno_);
int64_t k_open(const char* path, int flags, int mode);
int64_t k_stat(const char* path, LinuxStat* out);
int64_t k_fstat(int fd, LinuxStat* out);
int64_t k_lseek(int fd, int64_t off, int whence);
int64_t k_pread(int fd, void* p, size_t n, int64_t off);
int64_t k_pwrite(int fd, const void* p, size_t n, int64_t off);
int64_t k_unlink(const char* path);
int64_t k_rmdir(const char* path);
int64_t k_mkdir(const char* path, int mode);
int64_t k_rename(const char* from, const char* to);
int64_t k_access(const char* path, int mode);
int64_t k_ftruncate(int fd, int64_t len);
int64_t k_fsync(int fd);
int64_t k_getcwd(char* out, size_t len);
int64_t k_readlink(const char* path, char* out, size_t len);
int64_t k_statfs(const char* path, void* out);
int64_t k_fstatfs(int fd, void* out);
int64_t k_random(void* p, size_t n);
int cores_allowed(void);

// ---- sockets.c
int64_t k_socket(int domain, int type, int protocol);
int64_t k_bind(int fd, const void* sa, uint32_t len);
int64_t k_connect(int fd, const void* sa, uint32_t len);
int64_t k_listen(int fd, int backlog);
int64_t k_accept4(int fd, void* sa, uint32_t* len, int flags);
int64_t k_getsockname(int fd, void* sa, uint32_t* len);
int64_t k_getpeername(int fd, void* sa, uint32_t* len);
int64_t k_sendto(int fd, const void* p, size_t n, int flags, const void* sa, uint32_t len);
int64_t k_recvfrom(int fd, void* p, size_t n, int flags, void* sa, uint32_t* len);
int64_t k_sendmmsg(int fd, LinuxMmsg* m, unsigned n, int flags);
int64_t k_recvmmsg(int fd, LinuxMmsg* m, unsigned n, int flags, struct timespec* ts);
int64_t k_sendmsg(int fd, const LinuxMsg* m, int flags);
int64_t k_recvmsg(int fd, LinuxMsg* m, int flags);
int64_t k_setsockopt(int fd, int level, int opt, const void* v, uint32_t len);
int64_t k_getsockopt(int fd, int level, int opt, void* v, uint32_t* len);
int64_t k_shutdown(int fd, int how);
