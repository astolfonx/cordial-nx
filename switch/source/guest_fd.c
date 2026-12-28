// Descriptors Horizon has no kind for: eventfd, timerfd, pipe, epoll and the
// files under /proc. They are a libsysbase device, so each is an ordinary
// newlib descriptor and read(), close() and fdopen() work on it.
//
// One lock and one condition variable cover them all. A wait that also covers
// sockets cannot sleep in both places at once, so it alternates: MIXED_NS is
// the longest a wake-up from the other side is late.
#include "posix.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/iosupport.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define MIXED_NS 2000000ull
#define PIPE_SIZE 65536

enum { K_CONTENT = 1, K_RANDOM, K_NULL, K_EVENT, K_TIMER, K_PIPE, K_EPOLL };
enum { P_IN = 1, P_PRI = 2, P_OUT = 4, P_ERR = 8, P_HUP = 16, P_NVAL = 32 };
enum { E_ONESHOT = 1u << 30, E_ET = 1u << 31 };

typedef struct {
    uint8_t* buf;
    size_t head, len;
    int readers, writers;
} Pipe;

typedef struct {
    int fd;
    uint32_t events;
    uint64_t data;
    uint32_t seen;  // edge-triggered: what was reported
    uint32_t gen_in, gen_out;
} Watch;

typedef struct Node {
    int kind, refs, flags;
    char* data;  // K_CONTENT
    size_t len, off;
    uint32_t magic;
    uint64_t count;  // K_EVENT
    int clock;       // K_TIMER
    uint64_t at, every;
    Pipe *rx, *tx;  // K_PIPE
    Watch* watch;   // K_EPOLL
    int watches, watch_cap;
    struct Node* next_epoll;
} Node;

static Mutex g_lock;
static CondVar g_change;
static Node* g_epolls;
static Node* g_opening;  // handed to dev_open under g_open_lock
static Mutex g_open_lock;
static int g_device = -1, g_soc = -2;
static int g_flags[GUEST_FDS];
static uint32_t g_gen_in[GUEST_FDS], g_gen_out[GUEST_FDS];

static uint64_t now_ns(void) { return armTicksToNs(armGetSystemTick()); }

static __handle* handle(int fd) { return fd < 0 || fd >= GUEST_FDS ? NULL : __get_handle(fd); }

bool fd_is_virtual(int fd) {
    __handle* h = handle(fd);
    return h && (int)h->device == g_device;
}

bool fd_is_socket(int fd) {
    if (g_soc < 0) g_soc = FindDevice("soc:");
    __handle* h = handle(fd);
    return h && g_soc >= 0 && (int)h->device == g_soc;
}

static Node* node_get(int fd) {  // with g_lock held
    return fd_is_virtual(fd) ? *(Node**)__get_handle(fd)->fileStruct : NULL;
}

void fd_ready_again(int fd, int events) {
    if (fd < 0 || fd >= GUEST_FDS) return;
    if (events & P_IN) __atomic_fetch_add(&g_gen_in[fd], 1, __ATOMIC_RELAXED);
    if (events & P_OUT) __atomic_fetch_add(&g_gen_out[fd], 1, __ATOMIC_RELAXED);
}

void fd_set_flags(int fd, int flags) {
    if (fd >= 0 && fd < GUEST_FDS) g_flags[fd] = flags & ~(LO_CREAT | LO_EXCL | LO_TRUNC | LO_CLOEXEC);
}
int fd_get_flags(int fd) { return fd >= 0 && fd < GUEST_FDS ? g_flags[fd] : 0; }

static void pipe_unref(Pipe* p, int* side) {
    if (!p) return;
    --*side;
    if (!p->readers && !p->writers) {
        free(p->buf);
        free(p);
    }
}

static void node_unref(Node* n) {  // with g_lock held
    if (--n->refs) return;
    if (n->kind == K_EPOLL)
        for (Node** e = &g_epolls; *e; e = &(*e)->next_epoll)
            if (*e == n) {
                *e = n->next_epoll;
                break;
            }
    free(n->data);
    free(n->watch);
    free(n);
}

// ---- what a node does

static bool timer_due(const Node* n, uint64_t now) { return n->at && now >= n->at; }

static int node_ready(const Node* n) {  // P_*, with g_lock held
    switch (n->kind) {
    case K_EVENT: return (n->count ? P_IN : 0) | (n->count < UINT64_MAX - 1 ? P_OUT : 0);
    case K_TIMER: return timer_due(n, now_ns()) ? P_IN : 0;
    case K_PIPE: {
        int r = 0;
        if (n->rx) r |= n->rx->len ? P_IN : n->rx->writers ? 0 : P_HUP | (n->tx ? P_IN : 0);
        if (n->tx) r |= !n->tx->readers ? P_ERR | P_OUT : n->tx->len < PIPE_SIZE ? P_OUT : 0;
        return r;
    }
    case K_EPOLL: return 0;  // an epoll inside an epoll is refused by k_epoll_ctl
    default: return P_IN | P_OUT;
    }
}

static int64_t node_read_once(Node* n, uint8_t* p, size_t len) {
    switch (n->kind) {
    case K_CONTENT: {
        size_t k = n->off < n->len ? n->len - n->off : 0;
        if (k > len) k = len;
        memcpy(p, n->data + n->off, k);
        n->off += k;
        return k;
    }
    case K_NULL: return 0;
    case K_EVENT: {
        if (len < 8) return -LE_INVAL;
        if (!n->count) return -LE_AGAIN;
        uint64_t v = n->flags & 1 ? 1 : n->count;  // EFD_SEMAPHORE
        n->count -= v;
        memcpy(p, &v, 8);
        return 8;
    }
    case K_TIMER: {
        if (len < 8) return -LE_INVAL;
        uint64_t now = now_ns();
        if (!timer_due(n, now)) return -LE_AGAIN;
        uint64_t v = 1;
        if (n->every) {
            v += (now - n->at) / n->every;
            n->at += v * n->every;
        } else {
            n->at = 0;
        }
        memcpy(p, &v, 8);
        return 8;
    }
    case K_PIPE: {
        Pipe* q = n->rx;
        if (!q) return -LE_BADF;
        if (!q->len) return q->writers ? -LE_AGAIN : 0;
        size_t k = q->len < len ? q->len : len;
        for (size_t i = 0; i < k; i++) p[i] = q->buf[(q->head + i) % PIPE_SIZE];
        q->head = (q->head + k) % PIPE_SIZE;
        q->len -= k;
        return k;
    }
    }
    return -LE_INVAL;
}

static int64_t node_write_once(Node* n, const uint8_t* p, size_t len) {
    switch (n->kind) {
    case K_NULL: return len;
    case K_EVENT: {
        uint64_t v;
        if (len < 8) return -LE_INVAL;
        memcpy(&v, p, 8);
        if (v == UINT64_MAX) return -LE_INVAL;
        if (v > UINT64_MAX - 1 - n->count) return -LE_AGAIN;
        n->count += v;
        return 8;
    }
    case K_PIPE: {
        Pipe* q = n->tx;
        if (!q) return -LE_BADF;
        if (!q->readers) return -LE_PIPE;
        size_t room = PIPE_SIZE - q->len, k = room < len ? room : len;
        if (!k && len) return -LE_AGAIN;
        for (size_t i = 0; i < k; i++) q->buf[(q->head + q->len + i) % PIPE_SIZE] = p[i];
        q->len += k;
        return k;
    }
    }
    return -LE_INVAL;
}

static int64_t node_io(Node* n, void* p, size_t len, bool write) {
    if (n->kind == K_RANDOM) {
        if (write) return len;
        return k_random(p, len);
    }
    mutexLock(&g_lock);
    n->refs++;
    int64_t r;
    for (;;) {
        r = write ? node_write_once(n, p, len) : node_read_once(n, p, len);
        if (r != -LE_AGAIN || (n->flags & LO_NONBLOCK)) break;
        if (n->kind == K_TIMER && n->at) {
            uint64_t now = now_ns();
            condvarWaitTimeout(&g_change, &g_lock, n->at > now ? n->at - now : 0);
        } else {
            condvarWait(&g_change, &g_lock);
        }
    }
    if (r > 0) condvarWakeAll(&g_change);
    node_unref(n);
    mutexUnlock(&g_lock);
    return r;
}

// ---- the device

static ssize_t give(struct _reent* r, int64_t v) {
    if (v >= 0) return v;
    r->_errno = newlib_errno((int)-v);
    return -1;
}

static int dev_open(struct _reent* r, void* s, const char* path, int flags, int mode) {
    (void)path, (void)flags, (void)mode;
    if (!g_opening) return give(r, -LE_NOENT);
    *(Node**)s = g_opening;
    g_opening = NULL;
    return 0;
}

static int dev_close(struct _reent* r, void* s) {
    (void)r;
    Node* n = *(Node**)s;
    mutexLock(&g_lock);
    if (n->rx) pipe_unref(n->rx, &n->rx->readers);
    if (n->tx) pipe_unref(n->tx, &n->tx->writers);
    n->rx = n->tx = NULL;
    condvarWakeAll(&g_change);
    node_unref(n);
    mutexUnlock(&g_lock);
    return 0;
}

static ssize_t dev_write(struct _reent* r, void* s, const char* p, size_t n) { return give(r, node_io(*(Node**)s, (void*)p, n, true)); }
static ssize_t dev_read(struct _reent* r, void* s, char* p, size_t n) { return give(r, node_io(*(Node**)s, p, n, false)); }

static off_t dev_seek(struct _reent* r, void* s, off_t off, int whence) {
    Node* n = *(Node**)s;
    if (n->kind == K_NULL || n->kind == K_RANDOM) return 0;
    if (n->kind != K_CONTENT) return give(r, -29);  // ESPIPE
    off_t base = whence == SEEK_CUR ? (off_t)n->off : whence == SEEK_END ? (off_t)n->len : 0;
    if (base + off < 0) return give(r, -LE_INVAL);
    n->off = base + off;
    return n->off;
}

static int dev_fstat(struct _reent* r, void* s, struct stat* st) {
    (void)r;
    Node* n = *(Node**)s;
    memset(st, 0, sizeof *st);
    st->st_mode = n->kind == K_CONTENT ? S_IFREG | 0444 : n->kind == K_PIPE ? S_IFIFO | 0600 : S_IFCHR | 0666;
    st->st_nlink = 1;  // Linux gives /proc files a size of 0
    return 0;
}

static const devoptab_t g_dev = {
    .name = "witchbrew", .structSize = sizeof(Node*), .open_r = dev_open, .close_r = dev_close,
    .write_r = dev_write, .read_r = dev_read, .seek_r = dev_seek, .fstat_r = dev_fstat,
};

void fd_init(void) {
    g_device = AddDevice(&g_dev);
    if (g_device < 0) fatal_("no slot for the descriptor device");
}

static int node_open(Node* n, int flags) {
    n->refs = 1;
    n->flags |= flags & LO_NONBLOCK;
    mutexLock(&g_open_lock);
    g_opening = n;
    int fd = open("witchbrew:/", O_RDWR);
    g_opening = NULL;
    mutexUnlock(&g_open_lock);
    if (fd < 0) return -LE_MFILE;
    if (fd >= GUEST_FDS) {
        close(fd);
        return -LE_MFILE;
    }
    fd_set_flags(fd, flags | 2);
    return fd;
}

static int64_t node_new(int kind, int flags, Node** out) {
    Node* n = calloc(1, sizeof *n);
    if (!n) return -LE_NOMEM;
    n->kind = kind;
    int fd = node_open(n, flags);
    if (fd < 0) free(n);
    if (out) *out = n;
    return fd;
}

int fd_open_content(char* data, size_t len, uint32_t magic) {
    Node* n;
    int64_t fd = node_new(K_CONTENT, 0, &n);
    if (fd < 0) {
        free(data);
        return (int)fd;
    }
    n->data = data;
    n->len = len;
    n->magic = magic;
    return (int)fd;
}
int fd_open_random(void) { return (int)node_new(K_RANDOM, 0, NULL); }
int fd_open_null(void) { return (int)node_new(K_NULL, 0, NULL); }

uint32_t fd_fs_magic(int fd) {
    mutexLock(&g_lock);
    Node* n = node_get(fd);
    uint32_t m = n ? n->magic : 0;
    mutexUnlock(&g_lock);
    return m;
}

int64_t k_eventfd(unsigned initial, int flags) {
    Node* n;
    int64_t fd = node_new(K_EVENT, flags, &n);
    if (fd >= 0) {
        n->count = initial;
        n->flags |= flags & 1;
    }
    return fd;
}

int64_t k_timerfd_create(int clock, int flags) {
    if (clock != 0 && clock != 1 && clock != 7) return -LE_INVAL;
    Node* n;
    int64_t fd = node_new(K_TIMER, flags, &n);
    if (fd >= 0) n->clock = clock;
    return fd;
}

int64_t k_timerfd_settime(int fd, int flags, const struct timespec v[2], struct timespec old[2]) {
    int64_t out = -LE_INVAL;
    uint64_t every = v[0].tv_sec * 1000000000ull + v[0].tv_nsec, at = v[1].tv_sec * 1000000000ull + v[1].tv_nsec;
    mutexLock(&g_lock);
    Node* n = node_get(fd);
    if (n && n->kind == K_TIMER) {
        uint64_t now = now_ns();
        if (old) {
            uint64_t left = n->at > now ? n->at - now : n->at ? 1 : 0;
            old[0] = (struct timespec){n->every / 1000000000, n->every % 1000000000};
            old[1] = (struct timespec){left / 1000000000, left % 1000000000};
        }
        if (at && !(flags & 1)) {
            at += now;
        } else if (at && !n->clock) {  // absolute, on the wall clock
            struct timespec wall;
            clock_gettime(CLOCK_REALTIME, &wall);
            uint64_t w = wall.tv_sec * 1000000000ull + wall.tv_nsec;
            at = at > w ? now + (at - w) : now;
        }
        n->at = at;
        n->every = every;
        condvarWakeAll(&g_change);
        out = 0;
    }
    mutexUnlock(&g_lock);
    return out;
}

static Pipe* pipe_new(void) {
    Pipe* p = calloc(1, sizeof *p);
    if (p && !(p->buf = malloc(PIPE_SIZE))) {
        free(p);
        return NULL;
    }
    return p;
}

static int64_t pipe_pair(int fd[2], int flags, bool both) {
    Pipe *a = pipe_new(), *b = both ? pipe_new() : NULL;
    Node *r = NULL, *w = NULL;
    if (!a || (both && !b)) {
        if (a) free(a->buf);
        free(a);
        return -LE_NOMEM;
    }
    int64_t f0 = node_new(K_PIPE, flags, &r), f1 = f0 < 0 ? f0 : node_new(K_PIPE, flags, &w);
    if (f1 < 0) {
        if (f0 >= 0) close((int)f0);
        free(a->buf);
        free(a);
        if (b) free(b->buf);
        free(b);
        return f1;
    }
    a->readers = a->writers = 1;
    r->rx = w->tx = a;
    if (b) {
        b->readers = b->writers = 1;
        r->tx = w->rx = b;
    }
    fd[0] = (int)f0;
    fd[1] = (int)f1;
    return 0;
}

int64_t k_pipe(int fd[2], int flags) { return pipe_pair(fd, flags, false); }
int64_t k_socketpair(int domain, int type, int protocol, int fd[2]) {
    (void)protocol;
    if (domain != 1) return -LE_AFNOSUPPORT;
    // Datagram boundaries are not kept by a byte pipe.
    if ((type & 0xF) != 1) return -94;  // ESOCKTNOSUPPORT
    return pipe_pair(fd, type & LO_NONBLOCK, true);
}

// ---- reading and writing anything

int64_t k_read(int fd, void* p, size_t n) {
    if (!handle(fd)) return -LE_BADF;
    vmem_touch(p, n);
    // Eden's bsd service answers every Read with 0, which is an end of file.
    int64_t r = k_result(EMULATOR && fd_is_socket(fd) ? recv(fd, p, n, 0) : read(fd, p, n));
    fd_ready_again(fd, P_IN | (fd_is_virtual(fd) ? P_OUT : 0));
    return r;
}

int64_t k_write(int fd, const void* p, size_t n) {
    if (!handle(fd)) return -LE_BADF;
    vmem_touch(p, n);
    int64_t r = k_result(write(fd, p, n));
    if (r < (int64_t)n) fd_ready_again(fd, P_OUT);
    return r;
}

int64_t k_readv(int fd, const LinuxIov* v, int n) {
    int64_t total = 0;
    for (int i = 0; i < n; i++) {
        if (!v[i].len) continue;
        int64_t r = k_read(fd, v[i].base, v[i].len);
        if (r < 0) return total ? total : r;
        total += r;
        if ((size_t)r < v[i].len) break;
        if (fd_is_socket(fd) || fd_is_virtual(fd)) break;  // the next could block
    }
    return total;
}

int64_t k_writev(int fd, const LinuxIov* v, int n) {
    int64_t total = 0;
    for (int i = 0; i < n; i++) {
        if (!v[i].len) continue;
        int64_t r = k_write(fd, v[i].base, v[i].len);
        if (r < 0) return total ? total : r;
        total += r;
        if ((size_t)r < v[i].len) break;
    }
    return total;
}

int64_t k_close(int fd) {
    if (!handle(fd)) return -LE_BADF;
    mutexLock(&g_lock);
    for (Node* e = g_epolls; e; e = e->next_epoll)
        for (int i = 0; i < e->watches; i++)
            if (e->watch[i].fd == fd) e->watch[i--] = e->watch[--e->watches];
    mutexUnlock(&g_lock);
    return k_result(close(fd));
}

// ---- waiting

typedef struct {
    int fd, want, got;
} Want;

// One look at every descriptor. Sockets are asked with a wait of up to
// `sock_ms`. Returns how many are ready; `next` is lowered to the nearest
// timer. With g_lock held, which is dropped around the socket call.
static int scan(Want* w, int n, int sock_ms, uint64_t* next, bool* any_socket, bool* any_virtual) {
    struct pollfd small[32], *p = small;
    int ns = 0, ready = 0;
    *any_socket = *any_virtual = false;
    for (int i = 0; i < n; i++) {
        w[i].got = 0;
        if (w[i].fd < 0) continue;
        Node* v = node_get(w[i].fd);
        if (v) {
            *any_virtual = true;
            w[i].got = node_ready(v) & (w[i].want | P_ERR | P_HUP);
            if (v->kind == K_TIMER && v->at && (w[i].want & P_IN) && v->at < *next) *next = v->at;
        } else if (fd_is_socket(w[i].fd)) {
            ns++;
        } else {
            w[i].got = handle(w[i].fd) ? w[i].want & (P_IN | P_OUT) : P_NVAL;
        }
        ready += w[i].got != 0;
    }
    if (!ns) return ready;
    *any_socket = true;
    if (ns > 32 && !(p = malloc(ns * sizeof *p))) return ready;
    int k = 0;
    for (int i = 0; i < n; i++)
        if (w[i].fd >= 0 && !node_get(w[i].fd) && fd_is_socket(w[i].fd) && k < ns)
            p[k++] = (struct pollfd){.fd = w[i].fd, .events = (short)(w[i].want & (P_IN | P_PRI | P_OUT))};
    mutexUnlock(&g_lock);
    int r = poll(p, k, ready ? 0 : sock_ms);
    mutexLock(&g_lock);
    for (int i = 0, j = 0; r > 0 && i < n && j < k; i++)
        if (w[i].fd == p[j].fd && !w[i].got) {
            w[i].got = p[j++].revents & (P_IN | P_PRI | P_OUT | P_ERR | P_HUP | P_NVAL);
            ready += w[i].got != 0;
        }
    if (r < 0) errno = 0;
    if (p != small) free(p);
    return ready;
}

// Sleeps until something may have changed. False at the deadline.
static bool nap(uint64_t deadline, uint64_t next, bool any_socket) {
    uint64_t now = now_ns();
    if (now >= deadline) return false;
    uint64_t until = next < deadline ? next : deadline, ns = until > now ? until - now : 0;
    if (any_socket && ns > MIXED_NS) ns = MIXED_NS;
    if (ns) condvarWaitTimeout(&g_change, &g_lock, until == UINT64_MAX && !any_socket ? UINT64_MAX : ns);
    return true;
}

static uint64_t deadline_of(int64_t timeout_ns) { return timeout_ns < 0 ? UINT64_MAX : now_ns() + (uint64_t)timeout_ns; }

static int wait_for(Want* w, int n, int64_t timeout_ns) {
    uint64_t deadline = deadline_of(timeout_ns);
    int ready;
    mutexLock(&g_lock);
    for (;;) {
        uint64_t next = UINT64_MAX;
        bool sock, virt;
        ready = scan(w, n, 0, &next, &sock, &virt);
        if (ready || !nap(deadline, next, sock)) break;
    }
    mutexUnlock(&g_lock);
    return ready;
}

int64_t k_poll(LinuxPoll* p, uint64_t n, int64_t timeout_ns) {
    if (n > GUEST_FDS) return -LE_INVAL;
    Want* w = calloc(n ? n : 1, sizeof *w);
    if (!w) return -LE_NOMEM;
    for (uint64_t i = 0; i < n; i++) w[i] = (Want){p[i].fd, p[i].events, 0};
    int r = wait_for(w, (int)n, timeout_ns);
    for (uint64_t i = 0; i < n; i++) p[i].revents = (int16_t)w[i].got;
    free(w);
    return r;
}

int64_t k_select(int n, uint64_t* r, uint64_t* w, uint64_t* e, struct timeval* tv) {
    if (n < 0 || n > GUEST_FDS) return -LE_INVAL;
    Want* v = calloc(n ? n : 1, sizeof *v);
    if (!v) return -LE_NOMEM;
#define HAS(s, i) ((s) && (s)[(i) / 64] >> ((i) % 64) & 1)
    int k = 0;
    for (int i = 0; i < n; i++) {
        int want = (HAS(r, i) ? P_IN : 0) | (HAS(w, i) ? P_OUT : 0) | (HAS(e, i) ? P_PRI : 0);
        if (want) v[k++] = (Want){i, want, 0};
    }
    wait_for(v, k, tv ? tv->tv_sec * 1000000000ll + tv->tv_usec * 1000ll : -1);
    size_t bytes = (size_t)(n + 63) / 64 * 8;
    if (r) memset(r, 0, bytes);
    if (w) memset(w, 0, bytes);
    if (e) memset(e, 0, bytes);
    int64_t bits = 0;
    for (int i = 0; i < k; i++) {
        uint64_t b = 1ull << (v[i].fd % 64);
        int at = v[i].fd / 64;
        if (v[i].got & P_NVAL) bits = -LE_BADF;
        if (bits < 0) break;
        if ((v[i].want & P_IN) && (v[i].got & (P_IN | P_HUP | P_ERR))) r[at] |= b, bits++;
        if ((v[i].want & P_OUT) && (v[i].got & (P_OUT | P_ERR))) w[at] |= b, bits++;
        if ((v[i].want & P_PRI) && (v[i].got & P_PRI)) e[at] |= b, bits++;
    }
    free(v);
    return bits;
}

int64_t k_epoll_create(int flags) {
    Node* n;
    int64_t fd = node_new(K_EPOLL, flags & LO_CLOEXEC, &n);
    if (fd < 0) return fd;
    mutexLock(&g_lock);
    n->next_epoll = g_epolls;
    g_epolls = n;
    mutexUnlock(&g_lock);
    return fd;
}

int64_t k_epoll_ctl(int ep, int op, int fd, const LinuxEpollEvent* ev) {
    if (!handle(fd)) return -LE_BADF;
    mutexLock(&g_lock);
    Node *n = node_get(ep), *t = node_get(fd);
    int64_t out = 0;
    if (!n || n->kind != K_EPOLL || (t && t->kind == K_EPOLL)) {
        out = -LE_INVAL;
    } else if (!t && !fd_is_socket(fd)) {
        out = -LE_PERM;  // as Linux answers for a regular file
    } else {
        int i = 0;
        while (i < n->watches && n->watch[i].fd != fd) i++;
        bool have = i < n->watches;
        if (op == 1 && have) out = -LE_EXIST;
        else if (op != 1 && !have) out = -LE_NOENT;
        else if (op == 2) n->watch[i] = n->watch[--n->watches];
        else if (op == 1 || op == 3) {
            if (n->watches == n->watch_cap && op == 1) {
                Watch* w = realloc(n->watch, (n->watch_cap + 16) * sizeof *w);
                if (w) {
                    n->watch = w;
                    n->watch_cap += 16;
                } else {
                    out = -LE_NOMEM;
                }
            }
            if (!out) {
                n->watch[i] = (Watch){.fd = fd, .events = ev->events, .data = ev->data};
                if (op == 1) n->watches++;
            }
        } else out = -LE_INVAL;
        condvarWakeAll(&g_change);
    }
    mutexUnlock(&g_lock);
    return out;
}

int64_t k_epoll_wait(int ep, LinuxEpollEvent* out, int max, int64_t timeout_ns) {
    if (max <= 0) return -LE_INVAL;
    uint64_t deadline = deadline_of(timeout_ns);
    int64_t found = 0;
    Want* w = NULL;
    int cap = 0;
    mutexLock(&g_lock);
    Node* n = node_get(ep);
    if (!n || n->kind != K_EPOLL) {
        mutexUnlock(&g_lock);
        return n ? -LE_INVAL : -LE_BADF;
    }
    n->refs++;
    for (;;) {
        if (n->watches > cap) {
            free(w);
            cap = n->watches;
            w = malloc(cap * sizeof *w);
            if (!w) {
                found = -LE_NOMEM;
                break;
            }
        }
        int k = 0;
        for (int i = 0; i < n->watches; i++) {
            Watch* v = &n->watch[i];
            int want = (int)(v->events & (P_IN | P_PRI | P_OUT));
            // A disarmed one-shot, and an edge already reported, wait for
            // nothing; otherwise the scan would return at once each time.
            if (v->events & E_ET) {
                if (v->gen_in != __atomic_load_n(&g_gen_in[v->fd], __ATOMIC_RELAXED)) v->seen &= ~(P_IN | P_PRI);
                if (v->gen_out != __atomic_load_n(&g_gen_out[v->fd], __ATOMIC_RELAXED)) v->seen &= ~P_OUT;
            }
            if (v->events) w[k++] = (Want){v->fd, want, 0};
        }
        uint64_t next = UINT64_MAX;
        bool sock, virt;
        scan(w, k, 0, &next, &sock, &virt);
        for (int j = 0; j < k && found < max; j++) {
            if (!w[j].got) {
                for (int i = 0; i < n->watches; i++)
                    if (n->watch[i].fd == w[j].fd) n->watch[i].seen = 0;
                continue;
            }
            for (int i = 0; i < n->watches; i++) {
                Watch* v = &n->watch[i];
                if (v->fd != w[j].fd || !v->events) continue;
                uint32_t got = (uint32_t)w[j].got & ~(uint32_t)P_NVAL;
                if (v->events & E_ET) {
                    uint32_t fresh = got & ~v->seen;
                    v->seen = got;
                    v->gen_in = __atomic_load_n(&g_gen_in[v->fd], __ATOMIC_RELAXED);
                    v->gen_out = __atomic_load_n(&g_gen_out[v->fd], __ATOMIC_RELAXED);
                    if (!fresh) continue;
                }
                if (!got) continue;
                out[found++] = (LinuxEpollEvent){got, 0, v->data};
                if (v->events & E_ONESHOT) v->events = 0;
                break;
            }
        }
        if (found || !nap(deadline, next, sock)) break;
    }
    node_unref(n);
    mutexUnlock(&g_lock);
    free(w);
    return found;
}

// ---- fcntl, ioctl

int64_t k_fcntl(int fd, int cmd, uint64_t arg) {
    if (!handle(fd)) return -LE_BADF;
    switch (cmd) {
    case 1: return 1;  // F_GETFD: nothing can inherit it
    case 2: return 0;
    case 3: return g_flags[fd];
    case 4: {
        int fl = (g_flags[fd] & ~(LO_NONBLOCK | LO_APPEND)) | ((int)arg & (LO_NONBLOCK | LO_APPEND));
        if (fd_is_socket(fd)) {
            int64_t r = k_result(fcntl(fd, F_SETFL, arg & LO_NONBLOCK ? O_NONBLOCK : 0));
            if (r < 0) return r;
        }
        mutexLock(&g_lock);
        Node* n = node_get(fd);
        if (n) n->flags = (n->flags & ~LO_NONBLOCK) | (fl & LO_NONBLOCK);
        mutexUnlock(&g_lock);
        g_flags[fd] = fl;
        return 0;
    }
    case 5: ((int16_t*)arg)[0] = 2; return 0;  // F_GETLK: unlocked
    case 6: case 7: return 0;  // record locks bind processes, and there is one
    }
    logf_("fcntl(%d, %d) is not implemented", fd, cmd);
    return -LE_INVAL;
}

int64_t k_ioctl(int fd, uint64_t req, void* arg) {
    if (!handle(fd)) return -LE_BADF;
    if (req == 0x5421) return k_fcntl(fd, 4, *(int*)arg ? g_flags[fd] | LO_NONBLOCK : g_flags[fd] & ~LO_NONBLOCK);
    if (req == 0x541B) {  // FIONREAD
        if (fd_is_socket(fd)) return EMULATOR ? -LE_NOTTY : k_result(ioctl(fd, FIONREAD, arg));  // Eden has no Ioctl
        mutexLock(&g_lock);
        Node* n = node_get(fd);
        int64_t r = n && n->kind == K_PIPE && n->rx ? 0 : -LE_NOTTY;
        if (!r) *(int*)arg = (int)n->rx->len;
        mutexUnlock(&g_lock);
        return r;
    }
    if (req != 0x5401) logf_("ioctl(%d, %#llx) is not implemented", fd, (unsigned long long)req);
    return -LE_NOTTY;
}
