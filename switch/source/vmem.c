// mmap over Horizon.
//
// The engine's allocator reserves address space by the gigabyte and touches
// little of it. Horizon has no overcommit, so a reservation here is only
// address space, and a 64 KiB granule is backed the first time it is touched:
// the data abort arrives in exception.c, which calls vmem_fault and retries.
//
// Granules come from the heap and are mapped with svcMapProcessCodeMemory then
// made read-write. That is the one mapping an application can place anywhere
// in its address space and still pass to services (kernel state AliasCodeData,
// Atmosphere's kern_k_memory_block.hpp); svcMapProcessMemory needs a source
// the heap is not.
//
// An emulator does not deliver the abort: the read gives 0, the write is lost
// and the program carries on wrong. So there (EMULATOR) a granule is backed as
// soon as a page of it may be accessed. Address space alone still costs
// nothing, but memory the engine opens and never touches does, and when the
// heap runs out the engine is told ENOMEM.
#include "cordial.h"
#include <errno.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define GRANULE 0x10000ull
#define SLAB_GRANULES 32
#define L_EINVAL 22
#define L_ENOMEM 12
#define L_EACCES 13
#define L_EBADF 9

enum { P_READ = 1, P_WRITE = 2, P_EXEC = 4 };
enum { M_SHARED = 1, M_FIXED = 0x10, M_ANON = 0x20, M_FIXED_NOREPLACE = 0x100000 };

typedef struct Slab {
    struct Slab* next;
    uint8_t* mem;
    uint32_t used;  // one bit per granule
} Slab;

typedef struct Region {
    struct Region* next;
    uint64_t base, size;       // granule-aligned
    uint64_t live_pages;       // pages not yet unmapped
    VirtmemReservation* rv;
    uint8_t** backing;         // heap address of each granule, NULL when unbacked
    uint8_t* page;             // per page: P_* | PG_MAPPED | PG_CODE
} Region;

enum {
    PG_PROT = 7,
    PG_MAPPED = 8,  // the engine has not unmapped it
    PG_CODE = 16,   // kernel state AliasCode; without it, AliasCodeData
};

static RMutex g_lock;
static Slab* g_slabs;
static Region* g_regions;
static uint64_t g_reserved, g_committed;
static Handle g_self;

void vmem_init(void) { g_self = own_process(); }

static uint8_t* granule_get(void) {
    for (Slab* s = g_slabs; s; s = s->next) {
        if (s->used == UINT32_MAX) continue;
        int i = __builtin_ctz(~s->used);
        s->used |= 1u << i;
        return s->mem + (uint64_t)i * GRANULE;
    }
    Slab* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->mem = memalign(GRANULE, SLAB_GRANULES * GRANULE);
    if (!s->mem) {
        free(s);
        return NULL;
    }
    s->used = 1;
    s->next = g_slabs;
    g_slabs = s;
    return s->mem;
}

static void granule_put(uint8_t* p) {
    for (Slab** link = &g_slabs; *link; link = &(*link)->next) {
        Slab* s = *link;
        if (p < s->mem || p >= s->mem + SLAB_GRANULES * GRANULE) continue;
        s->used &= ~(1u << ((uint64_t)(p - s->mem) / GRANULE));
        if (!s->used) {
            *link = s->next;
            free(s->mem);
            free(s);
        }
        return;
    }
}

static uint32_t hos_perm(int prot) {
    if (prot & P_EXEC) return Perm_Rx;
    if (prot & P_WRITE) return Perm_Rw;
    return prot & P_READ ? Perm_R : Perm_None;
}

// One run of backed pages in one granule, all in one state, to `prot`.
//
// The kernel keeps code and data apart. A page starts as code; the first write
// permission makes it data for good, after which only svcSetMemoryPermission
// accepts it and nothing makes it executable. So data goes back to code by
// being unmapped and mapped again: same physical pages, same address. Another
// thread that touches it in between faults, waits here for g_lock and retries.
// (In an emulator that access is lost instead; no way round it is known.)
static bool set_run(Region* r, uint64_t p0, uint64_t p1, int prot) {
    const uint64_t per = GRANULE / PAGE;
    uint64_t dst = r->base + p0 * PAGE, len = (p1 - p0) * PAGE;
    uint64_t src = (uint64_t)r->backing[p0 / per] + (p0 % per) * PAGE;
    bool code = r->page[p0] & PG_CODE;
    Result rc = 0;
    if (!code && (prot & P_EXEC)) {
        rc = svcUnmapProcessCodeMemory(g_self, dst, src, len);
        if (R_SUCCEEDED(rc)) rc = svcMapProcessCodeMemory(g_self, dst, src, len);
        if (R_FAILED(rc)) {
            logf_("vmem: cannot make %#llx executable: %#x", (unsigned long long)dst, rc);
            return false;
        }
        code = true;
    }
    // The kernel cleans the data cache and drops the instruction cache itself
    // when it grants execute.
    if (code) rc = svcSetProcessMemoryPermission(g_self, dst, len, hos_perm(prot));
    else rc = svcSetMemoryPermission((void*)dst, len, hos_perm(prot));
    if (R_FAILED(rc)) {
        logf_("vmem: cannot protect %#llx+%#llx to %d: %#x", (unsigned long long)dst, (unsigned long long)len, prot, rc);
        return false;
    }
    if (prot & P_WRITE) code = false;
    for (uint64_t p = p0; p < p1; p++) r->page[p] = (uint8_t)((r->page[p] & PG_MAPPED) | prot | (code ? PG_CODE : 0));
    return true;
}

// Splits [p0, p1) into runs that share a granule, a state and a protection.
// `prot` < 0 means each page's own.
static bool commit(Region* r, uint64_t g);
static bool apply(Region* r, uint64_t p0, uint64_t p1, int prot) {
    const uint64_t per = GRANULE / PAGE;
    bool ok = true;
    while (p0 < p1) {
        uint64_t end = (p0 / per + 1) * per;
        if (end > p1) end = p1;
        uint64_t q = p0 + 1;
        while (q < end && r->page[q] == r->page[p0]) q++;
        int want = prot < 0 ? r->page[p0] & PG_PROT : prot;
        if (!r->backing[p0 / per]) {
            for (uint64_t p = p0; p < q; p++) r->page[p] = (uint8_t)((r->page[p] & ~PG_PROT) | want);
            if (EMULATOR && want && (r->page[p0] & PG_MAPPED) && !commit(r, p0 / per)) {
                logf_("vmem: no memory left to back %#llx, with %llu MB backed", (unsigned long long)(r->base + p0 * PAGE),
                      (unsigned long long)(g_committed >> 20));
                for (uint64_t p = p0; p < q; p++) r->page[p] &= (uint8_t)~PG_PROT;
                return false;
            }
        } else if (!set_run(r, p0, q, want)) {
            ok = false;
        }
        p0 = q;
    }
    return ok;
}

static bool commit(Region* r, uint64_t g) {
    if (r->backing[g]) return true;
    const uint64_t per = GRANULE / PAGE;
    uint8_t* src = granule_get();
    if (!src) return false;
    memset(src, 0, GRANULE);  // mmap promises zeroes
    uint64_t dst = r->base + g * GRANULE;
    Result rc = svcMapProcessCodeMemory(g_self, dst, (uint64_t)src, GRANULE);
    if (R_FAILED(rc)) {
        logf_("vmem: cannot back %#llx: %#x", (unsigned long long)dst, rc);
        granule_put(src);
        return false;
    }
    r->backing[g] = src;
    g_committed += GRANULE;
    for (uint64_t p = g * per; p < (g + 1) * per; p++) r->page[p] |= PG_CODE;
    return apply(r, g * per, (g + 1) * per, -1);
}

static void decommit(Region* r, uint64_t g) {
    uint8_t* src = r->backing[g];
    if (!src) return;
    const uint64_t per = GRANULE / PAGE;
    // The kernel unmaps one state at a time.
    for (uint64_t p = 0; p < per;) {
        uint64_t q = p + 1, at = g * per;
        while (q < per && (r->page[at + q] & PG_CODE) == (r->page[at + p] & PG_CODE)) q++;
        Result rc = svcUnmapProcessCodeMemory(g_self, r->base + (at + p) * PAGE, (uint64_t)src + p * PAGE, (q - p) * PAGE);
        if (R_FAILED(rc)) fatal_("vmem: cannot unback %#llx: %#x", (unsigned long long)(r->base + at * PAGE), rc);
        p = q;
    }
    r->backing[g] = NULL;
    g_committed -= GRANULE;
    granule_put(src);
}

static Region* find(uint64_t addr) {
    for (Region* r = g_regions; r; r = r->next)
        if (addr >= r->base && addr < r->base + r->size) return r;
    return NULL;
}

static void destroy(Region* r) {
    for (uint64_t g = 0; g < r->size / GRANULE; g++) decommit(r, g);
    virtmemLock();
    if (r->rv) virtmemRemoveReservation(r->rv);
    virtmemUnlock();
    for (Region** link = &g_regions; *link; link = &(*link)->next)
        if (*link == r) {
            *link = r->next;
            break;
        }
    g_reserved -= r->size;
    free(r->backing);
    free(r->page);
    free(r);
}

static Region* reserve(uint64_t len) {
    uint64_t size = ALIGN_UP(len, GRANULE);
    Region* r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->backing = calloc(size / GRANULE, sizeof *r->backing);
    r->page = calloc(1, size / PAGE);
    if (r->backing && r->page) {
        virtmemLock();
        void* va = virtmemFindCodeMemory(size + GRANULE, PAGE);
        if (va) {
            r->base = ALIGN_UP(va, GRANULE);
            r->rv = virtmemAddReservation((void*)r->base, size);
        }
        virtmemUnlock();
    }
    if (!r->rv) {
        free(r->backing);
        free(r->page);
        free(r);
        return NULL;
    }
    r->size = size;
    r->next = g_regions;
    g_regions = r;
    g_reserved += size;
    return r;
}

// Whole granules go back to the heap; the pages of a shared one are zeroed.
// `keep`: whatever may be accessed stays backed, for want of a fault to back
// it again.
static void discard(Region* r, uint64_t p0, uint64_t p1, bool keep) {
    const uint64_t per = GRANULE / PAGE;
    for (uint64_t g = p0 / per; g * per < p1; g++) {
        if (!r->backing[g]) continue;
        uint64_t a = g * per > p0 ? g * per : p0;
        uint64_t b = (g + 1) * per < p1 ? (g + 1) * per : p1;
        bool open = false;
        for (uint64_t p = a; keep && p < b; p++) open |= (r->page[p] & PG_PROT) != 0;
        if (b - a == per && !open) decommit(r, g);
        else
            for (uint64_t p = a; p < b;) {
                uint64_t q = p + 1;
                while (q < b && r->page[q] == r->page[p]) q++;
                int was = r->page[p] & PG_PROT;
                if ((was & P_WRITE) || apply(r, p, q, P_READ | P_WRITE)) {
                    memset((void*)(r->base + p * PAGE), 0, (q - p) * PAGE);
                    if (!(was & P_WRITE)) apply(r, p, q, was);
                }
                p = q;
            }
    }
}

static void touch_locked(uint64_t a, uint64_t len) {
    if (EMULATOR) return;  // backed since it was mapped
    uint64_t end = a + len;
    while (a < end) {
        Region* r = find(a);
        if (!r) return;  // the heap, a stack or the image: always backed
        commit(r, (a - r->base) / GRANULE);
        a = ALIGN_DOWN(a, GRANULE) + GRANULE;
    }
}

int64_t vmem_mmap(uint64_t addr, uint64_t len, int prot, int flags, int fd, int64_t off) {
    if (!len || (addr & (PAGE - 1) && flags & (M_FIXED | M_FIXED_NOREPLACE))) return -L_EINVAL;
    // The kernel has no writable and executable page. Refusing is what makes a
    // code generator use write-then-seal or fall back to its interpreter.
    if ((prot & P_EXEC) && (prot & P_WRITE)) {
        logf_("vmem: refused a writable and executable mapping of %#llx bytes", (unsigned long long)len);
        return -L_EACCES;
    }
    if (!(flags & M_ANON) && (flags & M_SHARED) && (prot & P_WRITE)) {
        logf_("vmem: refused a shared writable file mapping");
        return -L_EACCES;
    }
    len = ALIGN_UP(len, PAGE);
    rmutexLock(&g_lock);
    Region* r = NULL;
    int64_t out = -L_ENOMEM;
    if (flags & (M_FIXED | M_FIXED_NOREPLACE)) {
        r = find(addr);
        if (!r || addr + len > r->base + r->size) {
            logf_("vmem: refused MAP_FIXED at %#llx, outside every mapping", (unsigned long long)addr);
            goto done;
        }
        uint64_t p0 = (addr - r->base) / PAGE, p1 = p0 + len / PAGE;
        if (flags & M_FIXED_NOREPLACE) {
            for (uint64_t p = p0; p < p1; p++)
                if (r->page[p] & PG_MAPPED) {
                    out = -17;  // EEXIST
                    goto done;
                }
        }
        discard(r, p0, p1, false);
    } else {
        r = reserve(len);
        if (!r) goto done;
        addr = r->base;
    }
    uint64_t p0 = (addr - r->base) / PAGE, p1 = p0 + len / PAGE;
    for (uint64_t p = p0; p < p1; p++)
        if (!(r->page[p] & PG_MAPPED)) {
            r->page[p] |= PG_MAPPED;
            r->live_pages++;
        }
    if (!(flags & M_ANON)) {
        off_t was = lseek(fd, 0, SEEK_CUR);
        if (was < 0 || lseek(fd, off, SEEK_SET) < 0) {
            out = -L_EBADF;
            goto failed;
        }
        if (!apply(r, p0, p1, P_READ | P_WRITE)) goto failed;
        touch_locked(addr, len);
        for (uint64_t at = 0; at < len;) {
            ssize_t n = read(fd, (void*)(addr + at), len - at);
            if (n <= 0) break;
            at += n;
        }
        lseek(fd, was, SEEK_SET);
    }
    if (apply(r, p0, p1, prot)) {
        out = (int64_t)addr;
        goto done;
    }
failed:
    // Nothing may be left behind that the engine does not know of.
    if (!(flags & (M_FIXED | M_FIXED_NOREPLACE))) destroy(r);
    else apply(r, p0, p1, 0);
done:
    rmutexUnlock(&g_lock);
    return out;
}

int64_t vmem_munmap(uint64_t addr, uint64_t len) {
    if (addr & (PAGE - 1) || !len) return -L_EINVAL;
    len = ALIGN_UP(len, PAGE);
    rmutexLock(&g_lock);
    for (uint64_t at = addr; at < addr + len;) {
        Region* r = find(at);
        if (!r) {
            at += PAGE;
            continue;
        }
        uint64_t end = r->base + r->size < addr + len ? r->base + r->size : addr + len;
        uint64_t p0 = (at - r->base) / PAGE, p1 = (end - r->base) / PAGE;
        for (uint64_t p = p0; p < p1; p++)
            if (r->page[p] & PG_MAPPED) {
                r->page[p] &= (uint8_t)~PG_MAPPED;
                r->live_pages--;
            }
        at = end;
        if (!r->live_pages) {
            destroy(r);
            continue;
        }
        const uint64_t per = GRANULE / PAGE;
        for (uint64_t g = p0 / per; g * per < p1; g++) {
            bool live = false;
            for (uint64_t p = g * per; p < (g + 1) * per; p++) live |= r->page[p] & PG_MAPPED;
            if (!live) decommit(r, g);
        }
        // What shares a granule with a live page stays, unreadable; a later
        // MAP_FIXED clears it.
        apply(r, p0, p1, 0);
    }
    rmutexUnlock(&g_lock);
    return 0;
}

int64_t vmem_mprotect(uint64_t addr, uint64_t len, int prot) {
    if (addr & (PAGE - 1)) return -L_EINVAL;
    if ((prot & P_EXEC) && (prot & P_WRITE)) {
        logf_("vmem: refused to make %#llx writable and executable", (unsigned long long)addr);
        return -L_EACCES;
    }
    len = ALIGN_UP(len, PAGE);
    prot &= PG_PROT;
    int64_t out = 0;
    rmutexLock(&g_lock);
    Region* r = find(addr);
    if (r) {
        if (addr + len > r->base + r->size) out = -L_ENOMEM;
        else if (!apply(r, (addr - r->base) / PAGE, (addr - r->base + len) / PAGE, prot)) out = EMULATOR ? -L_ENOMEM : -L_EACCES;
    } else if ((prot & P_EXEC) || module_at(addr)) {
        // The engine's own image: elf_load.c set it once, and code stays code.
        out = -L_EACCES;
    } else if (R_FAILED(svcSetMemoryPermission((void*)addr, len, hos_perm(prot)))) {
        out = -L_EACCES;
    }
    rmutexUnlock(&g_lock);
    return out;
}

int64_t vmem_madvise(uint64_t addr, uint64_t len, int advice) {
    if (addr & (PAGE - 1)) return -L_EINVAL;
    if (advice != 4) return 0;  // only MADV_DONTNEED changes what a read returns
    rmutexLock(&g_lock);
    Region* r = find(addr);
    if (r) {
        uint64_t end = addr + ALIGN_UP(len, PAGE);
        if (end > r->base + r->size) end = r->base + r->size;
        discard(r, (addr - r->base) / PAGE, (end - r->base) / PAGE, EMULATOR);
    }
    rmutexUnlock(&g_lock);
    return r ? 0 : -L_ENOMEM;
}

int64_t vmem_mremap(uint64_t addr, uint64_t old_len, uint64_t new_len, int flags) {
    old_len = ALIGN_UP(old_len, PAGE);
    new_len = ALIGN_UP(new_len, PAGE);
    if (new_len <= old_len) {
        if (new_len < old_len) vmem_munmap(addr + new_len, old_len - new_len);
        return addr;
    }
    if (!(flags & 1)) return -L_ENOMEM;  // MREMAP_MAYMOVE
    int64_t to = vmem_mmap(0, new_len, P_READ | P_WRITE, M_ANON | 2, -1, 0);
    if (to < 0) return to;
    memcpy((void*)to, (void*)addr, old_len);
    vmem_munmap(addr, old_len);
    return to;
}

bool vmem_fault(uint64_t addr, int need) {
    rmutexLock(&g_lock);
    Region* r = find(addr);
    bool ok = false;
    if (r) {
        uint8_t pg = r->page[(addr - r->base) / PAGE];
        // Backed already is still a retry: another thread did it, or was
        // moving the page between code and data. A protection the access does
        // not have is not, or this would spin.
        ok = (pg & PG_MAPPED) && (pg & need) == need && commit(r, (addr - r->base) / GRANULE);
    }
    rmutexUnlock(&g_lock);
    return ok;
}

void vmem_touch(const void* p, size_t len) {
    if (!p || !len) return;
    rmutexLock(&g_lock);
    touch_locked((uint64_t)p, len);
    rmutexUnlock(&g_lock);
}

bool vmem_query(uint64_t addr, uint64_t* end, int* prot, bool* mapped) {
    rmutexLock(&g_lock);
    Region* r = find(addr);
    if (r) {
        uint64_t p = (addr - r->base) / PAGE, q = p + 1, n = r->size / PAGE;
        while (q < n && !((r->page[q] ^ r->page[p]) & (PG_PROT | PG_MAPPED))) q++;
        *end = r->base + q * PAGE;
        *prot = r->page[p] & PG_PROT;
        *mapped = r->page[p] & PG_MAPPED;
    }
    rmutexUnlock(&g_lock);
    return r;
}

uint64_t vmem_next(uint64_t addr) {
    uint64_t best = UINT64_MAX;
    rmutexLock(&g_lock);
    for (Region* r = g_regions; r; r = r->next)
        if (r->base > addr && r->base < best) best = r->base;
    rmutexUnlock(&g_lock);
    return best;
}

void vmem_stats(uint64_t* reserved, uint64_t* committed) {
    *reserved = g_reserved;
    *committed = g_committed;
}
