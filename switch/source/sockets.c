// Linux's socket numbers and layouts to libnx's, which are BSD's. Horizon's
// bsd service has no IPv6, so AF_INET6 is refused the way a Linux without it
// refuses.
#include "posix.h"
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

enum { P_IN = 1, P_OUT = 4 };

// The sockets of an emulator, from reading Eden's core/hle/service/sockets/
// bsd.cpp and core/internal_network/network.cpp: SendMMsg and RecvMMsg do not
// exist, MSG_DONTWAIT works for receiving alone, and every other flag is
// ignored, so that a peek takes the data away. What it would get wrong is done
// here, or refused.
static int64_t emu_refuse(int flags) {
    logf_("socket flags %#x are not implemented in an emulator", flags);
    return -95;  // EOPNOTSUPP
}

static int64_t sa_in(const void* sa, uint32_t len, struct sockaddr_in* out) {
    uint16_t family;
    if (!sa || len < 2) return -LE_INVAL;
    memcpy(&family, sa, 2);
    if (family != 2) return -LE_AFNOSUPPORT;
    if (len < 16) return -LE_INVAL;
    memcpy(out, sa, 16);
    out->sin_len = 16;
    out->sin_family = AF_INET;
    return 0;
}

static void sa_out(const struct sockaddr_in* in, void* sa, uint32_t* len) {
    if (!sa || !len) return;
    uint8_t b[16];
    memcpy(b, in, 16);
    b[0] = in->sin_family;
    b[1] = 0;
    memcpy(sa, b, *len < 16 ? *len : 16);
    *len = 16;
}

static int msg_flags(int f) {
    int o = f & 7;
    if (f & 0x20) o |= MSG_TRUNC;
    if (f & 0x40) o |= MSG_DONTWAIT;
    if (f & 0x80) o |= MSG_EOR;
    if (f & 0x100) o |= MSG_WAITALL;
    if (f & 0x4000) o |= MSG_NOSIGNAL;
    if (f & 0x10000) o |= MSG_WAITFORONE;
    return o;
}

static int msg_flags_back(int f) {
    return (f & 7) | (f & MSG_TRUNC ? 0x20 : 0) | (f & MSG_CTRUNC ? 8 : 0) | (f & MSG_EOR ? 0x80 : 0);
}

static int64_t opened(int64_t fd, int flags) {
    if (fd < 0) return fd;
    fd_set_flags((int)fd, 2);
    if (flags & LO_NONBLOCK) k_fcntl((int)fd, 4, LO_NONBLOCK);
    return fd;
}

int64_t k_socket(int domain, int type, int protocol) {
    if (domain != 2) return -LE_AFNOSUPPORT;
    return opened(k_result(socket(AF_INET, type & 0xF, protocol)), type);
}

int64_t k_bind(int fd, const void* sa, uint32_t len) {
    struct sockaddr_in a;
    int64_t r = sa_in(sa, len, &a);
    return r ? r : k_result(bind(fd, (struct sockaddr*)&a, sizeof a));
}

int64_t k_connect(int fd, const void* sa, uint32_t len) {
    struct sockaddr_in a;
    int64_t r = sa_in(sa, len, &a);
    if (r) return r;
    r = k_result(connect(fd, (struct sockaddr*)&a, sizeof a));
    if (EMULATOR && r == -LE_AGAIN) r = -115;  // EINPROGRESS: what a Windows host's WSAEWOULDBLOCK meant
    fd_ready_again(fd, P_IN | P_OUT);
    return r;
}

int64_t k_listen(int fd, int backlog) { return k_result(listen(fd, backlog)); }

int64_t k_accept4(int fd, void* sa, uint32_t* len, int flags) {
    struct sockaddr_in a = {0};
    socklen_t n = sizeof a;
    int64_t r = k_result(accept(fd, (struct sockaddr*)&a, &n));
    fd_ready_again(fd, P_IN);
    if (r >= 0) sa_out(&a, sa, len);
    return opened(r, flags);
}

int64_t k_getsockname(int fd, void* sa, uint32_t* len) {
    struct sockaddr_in a = {0};
    socklen_t n = sizeof a;
    int64_t r = k_result(getsockname(fd, (struct sockaddr*)&a, &n));
    if (!r) sa_out(&a, sa, len);
    return r;
}

int64_t k_getpeername(int fd, void* sa, uint32_t* len) {
    struct sockaddr_in a = {0};
    socklen_t n = sizeof a;
    int64_t r = k_result(getpeername(fd, (struct sockaddr*)&a, &n));
    if (!r) sa_out(&a, sa, len);
    return r;
}

static int64_t send_one(int fd, const void* p, size_t n, int flags, const struct sockaddr_in* a) {
    if (EMULATOR) {
        if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL)) return emu_refuse(flags);
        struct pollfd w = {.fd = fd, .events = POLLOUT};
        if (flags & MSG_DONTWAIT && poll(&w, 1, 0) == 0) return -LE_AGAIN;
        flags = 0;  // it never raises SIGPIPE
    }
    return k_result(sendto(fd, p, n, flags, (const struct sockaddr*)a, a ? sizeof *a : 0));
}

static int64_t recv_one(int fd, void* p, size_t n, int flags, struct sockaddr_in* a, socklen_t* alen) {
    if (EMULATOR) {
        if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL)) return emu_refuse(flags);
        flags &= MSG_DONTWAIT;
    }
    return k_result(recvfrom(fd, p, n, flags, (struct sockaddr*)a, alen));
}

int64_t k_sendto(int fd, const void* p, size_t n, int flags, const void* sa, uint32_t len) {
    if (fd_is_virtual(fd)) return sa ? -106 : k_write(fd, p, n);  // EISCONN
    struct sockaddr_in a;
    if (sa) {
        int64_t r = sa_in(sa, len, &a);
        if (r) return r;
    }
    vmem_touch(p, n);
    int64_t r = send_one(fd, p, n, msg_flags(flags), sa ? &a : NULL);
    if (r < (int64_t)n) fd_ready_again(fd, P_OUT);
    return r;
}

int64_t k_recvfrom(int fd, void* p, size_t n, int flags, void* sa, uint32_t* len) {
    if (fd_is_virtual(fd)) return flags & ~0x4000 ? -LE_INVAL : k_read(fd, p, n);
    struct sockaddr_in a = {0};
    socklen_t alen = sizeof a;
    vmem_touch(p, n);
    int64_t r = recv_one(fd, p, n, msg_flags(flags), &a, &alen);
    fd_ready_again(fd, P_IN);
    if (r >= 0 && sa && len) {
        if (alen) sa_out(&a, sa, len);
        else *len = 0;
    }
    return r;
}

// One message through one buffer.
static int64_t message(int fd, struct mmsghdr* m, int flags, bool send) {
    struct msghdr* h = &m->msg_hdr;
    size_t len = 0, at = 0;
    for (int i = 0; i < h->msg_iovlen; i++) len += h->msg_iov[i].iov_len;
    uint8_t* b = malloc(len ? len : 1);
    if (!b) return -LE_NOMEM;
    int64_t r;
    if (send) {
        for (int i = 0; i < h->msg_iovlen; at += h->msg_iov[i++].iov_len)
            if (h->msg_iov[i].iov_len) memcpy(b + at, h->msg_iov[i].iov_base, h->msg_iov[i].iov_len);
        r = send_one(fd, b, len, flags, h->msg_name);
    } else {
        struct sockaddr_in a = {0};
        socklen_t alen = sizeof a;
        r = recv_one(fd, b, len, flags, &a, &alen);
        for (int i = 0; i < h->msg_iovlen && r > (int64_t)at; at += h->msg_iov[i++].iov_len) {
            size_t n = (size_t)r - at < h->msg_iov[i].iov_len ? (size_t)r - at : h->msg_iov[i].iov_len;
            if (n) memcpy(h->msg_iov[i].iov_base, b + at, n);
        }
        if (r >= 0 && h->msg_name) memcpy(h->msg_name, &a, sizeof a);
        h->msg_flags = 0;
    }
    free(b);
    if (r >= 0) m->msg_len = (unsigned)r;
    return r;
}

// sendmmsg and recvmmsg by hand, for an emulator. As in Linux, an error after
// the first message is left for the next call to find, and the timeout is only
// looked at between messages.
static int64_t batch_by_hand(int fd, struct mmsghdr* v, unsigned n, int flags, const struct timespec* ts, bool send) {
    uint64_t start = armTicksToNs(armGetSystemTick());
    for (unsigned i = 0; i < n; i++) {
        int f = flags & ~MSG_WAITFORONE;
        if (i && flags & MSG_WAITFORONE) f |= MSG_DONTWAIT;
        int64_t r = message(fd, &v[i], f, send);
        if (r < 0) return i ? (int64_t)i : r;
        if (ts && armTicksToNs(armGetSystemTick()) - start >= (uint64_t)ts->tv_sec * 1000000000ull + (uint64_t)ts->tv_nsec) return i + 1;
    }
    return n;
}

// The real sendmmsg and recvmmsg, so a batch stays one service call.
static int64_t batch(int fd, LinuxMmsg* m, unsigned n, int flags, struct timespec* ts, bool send) {
    if (n > 32) n = 32;  // libnx refuses more
    struct mmsghdr* v = calloc(n, sizeof *v);
    struct sockaddr_in* a = calloc(n, sizeof *a);
    int64_t r = v && a ? 0 : -LE_NOMEM;
    for (unsigned i = 0; !r && i < n; i++) {
        LinuxMsg* h = &m[i].hdr;
        struct msghdr* o = &v[i].msg_hdr;
        if (send && h->controllen) {
            // Dropping it would send something else: a segmentation size, a
            // source address.
            logf_("sendmsg with %zu bytes of control data is not implemented", h->controllen);
            r = -LE_INVAL;
        }
        if (send && h->name) r = r ? r : sa_in(h->name, h->namelen, &a[i]);
        o->msg_name = h->name ? &a[i] : NULL;
        o->msg_namelen = h->name ? sizeof a[i] : 0;
        o->msg_iov = (struct iovec*)h->iov;
        o->msg_iovlen = (int)h->iovlen;
        for (size_t k = 0; k < h->iovlen; k++) vmem_touch(h->iov[k].base, h->iov[k].len);
    }
    if (!r && n && EMULATOR) r = batch_by_hand(fd, v, n, msg_flags(flags), ts, send);
    else if (!r && n) r = k_result(send ? sendmmsg(fd, v, n, msg_flags(flags)) : recvmmsg(fd, v, n, msg_flags(flags), ts));
    fd_ready_again(fd, send ? P_OUT : P_IN);
    for (int64_t i = 0; i < r; i++) {
        m[i].len = (uint32_t)v[i].msg_len;
        if (send) continue;
        LinuxMsg* h = &m[i].hdr;
        if (h->name) sa_out(&a[i], h->name, &h->namelen);
        h->controllen = 0;
        h->flags = msg_flags_back(v[i].msg_hdr.msg_flags);
    }
    free(v);
    free(a);
    return r;
}

int64_t k_sendmmsg(int fd, LinuxMmsg* m, unsigned n, int flags) { return batch(fd, m, n, flags, NULL, true); }
int64_t k_recvmmsg(int fd, LinuxMmsg* m, unsigned n, int flags, struct timespec* ts) { return batch(fd, m, n, flags, ts, false); }

int64_t k_sendmsg(int fd, const LinuxMsg* m, int flags) {
    if (fd_is_virtual(fd)) return m->controllen ? -LE_INVAL : k_writev(fd, m->iov, (int)m->iovlen);
    LinuxMmsg one = {.hdr = *m};
    int64_t r = batch(fd, &one, 1, flags, NULL, true);
    return r < 0 ? r : one.len;
}

int64_t k_recvmsg(int fd, LinuxMsg* m, int flags) {
    if (fd_is_virtual(fd)) {
        m->controllen = m->namelen = 0;
        m->flags = 0;
        return k_readv(fd, m->iov, (int)m->iovlen);
    }
    LinuxMmsg one = {.hdr = *m};
    int64_t r = batch(fd, &one, 1, flags, NULL, false);
    if (r < 0) return r;
    *m = one.hdr;
    return one.len;
}

// {Linux level, option} to {libnx level, option}.
static const struct { int l, o, bl, bo; } g_opts[] = {
    {1, 1, SOL_SOCKET, SO_DEBUG}, {1, 2, SOL_SOCKET, SO_REUSEADDR}, {1, 3, SOL_SOCKET, SO_TYPE},
    {1, 4, SOL_SOCKET, SO_ERROR}, {1, 5, SOL_SOCKET, SO_DONTROUTE}, {1, 6, SOL_SOCKET, SO_BROADCAST},
    {1, 7, SOL_SOCKET, SO_SNDBUF}, {1, 8, SOL_SOCKET, SO_RCVBUF}, {1, 9, SOL_SOCKET, SO_KEEPALIVE},
    {1, 10, SOL_SOCKET, SO_OOBINLINE}, {1, 13, SOL_SOCKET, SO_LINGER}, {1, 15, SOL_SOCKET, SO_REUSEPORT},
    {1, 18, SOL_SOCKET, SO_RCVLOWAT}, {1, 19, SOL_SOCKET, SO_SNDLOWAT}, {1, 20, SOL_SOCKET, SO_RCVTIMEO},
    {1, 21, SOL_SOCKET, SO_SNDTIMEO}, {6, 1, IPPROTO_TCP, TCP_NODELAY}, {6, 2, IPPROTO_TCP, TCP_MAXSEG},
    {6, 3, IPPROTO_TCP, TCP_NOPUSH}, {6, 4, IPPROTO_TCP, TCP_KEEPIDLE}, {6, 5, IPPROTO_TCP, TCP_KEEPINTVL},
    {6, 6, IPPROTO_TCP, TCP_KEEPCNT}, {0, 1, IPPROTO_IP, IP_TOS}, {0, 2, IPPROTO_IP, IP_TTL},
    {0, 32, IPPROTO_IP, IP_MULTICAST_IF}, {0, 33, IPPROTO_IP, IP_MULTICAST_TTL}, {0, 34, IPPROTO_IP, IP_MULTICAST_LOOP},
    {0, 35, IPPROTO_IP, IP_ADD_MEMBERSHIP}, {0, 36, IPPROTO_IP, IP_DROP_MEMBERSHIP},
};

static bool option(int level, int opt, int* bl, int* bo) {
    for (size_t i = 0; i < sizeof g_opts / sizeof *g_opts; i++)
        if (g_opts[i].l == level && g_opts[i].o == opt) {
            *bl = g_opts[i].bl;
            *bo = g_opts[i].bo;
            return true;
        }
    return false;
}

int64_t k_setsockopt(int fd, int level, int opt, const void* v, uint32_t len) {
    int bl, bo;
    if (level == 0 && opt == 10 && len >= 4) {  // IP_MTU_DISCOVER
        int df = *(const int*)v >= 2;
        return k_result(setsockopt(fd, IPPROTO_IP, IP_DONTFRAG, &df, sizeof df));
    }
    if (!option(level, opt, &bl, &bo)) {
        logf_("setsockopt(%d, %d) has no counterpart", level, opt);
        return -LE_NOPROTOOPT;
    }
    if (EMULATOR && level == 1) {
        // Eden says yes to an option it does not know, and takes a timeout as
        // 32 bits of milliseconds.
        if (opt == 20 || opt == 21) {
            if (len < sizeof(struct timeval)) return -LE_INVAL;
            const struct timeval* tv = v;
            uint64_t ms = (uint64_t)tv->tv_sec * 1000 + (uint64_t)(tv->tv_usec + 999) / 1000;
            uint32_t m = ms > INT32_MAX ? INT32_MAX : (uint32_t)ms;
            return k_result(setsockopt(fd, bl, bo, &m, sizeof m));
        }
        if (opt != 2 && opt != 6 && opt != 7 && opt != 8 && opt != 9 && opt != 13) return -LE_NOPROTOOPT;
    }
    return k_result(setsockopt(fd, bl, bo, v, len));
}

int _convert_errno(int bsd);  // libnx's

int64_t k_getsockopt(int fd, int level, int opt, void* v, uint32_t* len) {
    int bl, bo;
    if (!option(level, opt, &bl, &bo)) {
        logf_("getsockopt(%d, %d) has no counterpart", level, opt);
        return -LE_NOPROTOOPT;
    }
    // Eden answers SO_ERROR; the rest it calls a success and leaves at 0.
    if (EMULATOR && (level != 1 || opt != 4)) return -LE_NOPROTOOPT;
    socklen_t n = *len;
    int64_t r = k_result(getsockopt(fd, bl, bo, v, &n));
    if (r < 0) return r;
    *len = n;
    if (level == 1 && opt == 4 && n >= 4 && *(int*)v) *(int*)v = linux_errno(_convert_errno(*(int*)v));
    return 0;
}

int64_t k_shutdown(int fd, int how) {
    fd_ready_again(fd, P_IN | P_OUT);
    return k_result(shutdown(fd, how));
}
