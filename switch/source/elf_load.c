// Loads an Android arm64 shared object into this process.
//
// The segments are read into heap memory, relocated there against the address
// they will run at, and then aliased to it with svcMapProcessCodeMemory. The
// engine's bytes are relocated and called, never changed (ADR-001).
#include "cordial.h"
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} Ehdr;
typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} Phdr;
typedef struct {
    int64_t tag;
    uint64_t val;
} Dyn;
typedef struct {
    uint32_t name;
    uint8_t info, other;
    uint16_t shndx;
    uint64_t value, size;
} Sym;
typedef struct {
    uint64_t offset, info;
    int64_t addend;
} Rela;

enum { PT_LOAD_ = 1, PT_DYNAMIC_ = 2, PT_TLS_ = 7, PT_RELRO_ = 0x6474e552 };
enum { F_X = 1, F_W = 2, F_R = 4 };
enum { R_ABS64 = 257, R_GLOB_DAT = 1025, R_JUMP_SLOT = 1026, R_RELATIVE = 1027 };

#define MISSING_PAGES 8
#define MISSING_MAX (MISSING_PAGES * 256 - 1)

struct Module {
    Module* next;
    char name[64];
    char path[256], shown[256];
    uint8_t* image;  // where it is written
    uint64_t base;   // where it runs, less the lowest p_vaddr
    uint64_t lo, size;
    VirtmemReservation* rv;
    Phdr* ph;
    int phnum;
    const Sym* sym;
    const char* str;
    const uint32_t* gnu_hash;
    uint32_t nsyms;
    uint64_t init, init_array, init_count;
    const char** missing;  // name of each import nothing answers
    int missing_count;
};

static Module* g_modules;

// Addresses inside the image while it is still being written.
#define AT(m, vaddr) ((void*)((m)->image + ((vaddr) - (m)->lo)))
// And once it runs.
#define RUN(m, vaddr) ((m)->base + (vaddr))

const char* module_name(const Module* m) { return m->name; }
const char* module_path(const Module* m) { return m->path; }
const char* module_shown(const Module* m) { return m->shown; }
uint64_t module_base(const Module* m) { return m->base; }

Module* module_named(const char* file) {
    for (Module* m = g_modules; m; m = m->next)
        if (!strcmp(m->name, file)) return m;
    return NULL;
}

static uint32_t gnu_hash(const char* s) {
    uint32_t h = 5381;
    for (; *s; s++) h = h * 33 + (uint8_t)*s;
    return h;
}

static const Sym* find_symbol(const Module* m, const char* name) {
    const uint32_t* t = m->gnu_hash;
    if (!t) return NULL;
    uint32_t nbuckets = t[0], symoffset = t[1], bloom_size = t[2], shift = t[3];
    const uint64_t* bloom = (const uint64_t*)(t + 4);
    const uint32_t* buckets = (const uint32_t*)(bloom + bloom_size);
    const uint32_t* chain = buckets + nbuckets;
    uint32_t h = gnu_hash(name);
    uint64_t word = bloom[(h / 64) % bloom_size];
    if (!(word >> (h % 64) & 1) || !(word >> ((h >> shift) % 64) & 1)) return NULL;
    uint32_t i = buckets[h % nbuckets];
    if (i < symoffset) return NULL;
    for (;; i++) {
        uint32_t c = chain[i - symoffset];
        if ((c | 1) == (h | 1) && !strcmp(name, m->str + m->sym[i].name) && m->sym[i].shndx) return &m->sym[i];
        if (c & 1) return NULL;
    }
}

static uint32_t count_symbols(const uint32_t* t) {
    uint32_t nbuckets = t[0], symoffset = t[1], bloom_size = t[2], last = 0;
    const uint32_t* buckets = t + 4 + bloom_size * 2;
    const uint32_t* chain = buckets + nbuckets;
    for (uint32_t i = 0; i < nbuckets; i++)
        if (buckets[i] > last) last = buckets[i];
    if (last < symoffset) return symoffset;
    while (!(chain[last - symoffset] & 1)) last++;
    return last + 1;
}

void* module_symbol(const Module* m, const char* name) {
    const Sym* s = find_symbol(m, name);
    return s ? (void*)RUN(m, s->value) : NULL;
}

Module* module_at(uint64_t addr) {
    for (Module* m = g_modules; m; m = m->next)
        if (addr >= m->base + m->lo && addr < m->base + m->lo + m->size) return m;
    return NULL;
}

const char* module_nearest(const Module* m, uint64_t addr, uint64_t* start) {
    const Sym* best = NULL;
    for (uint32_t i = 1; i < m->nsyms; i++) {
        const Sym* s = &m->sym[i];
        if (!s->shndx || RUN(m, s->value) > addr) continue;
        if (!best || s->value > best->value) best = s;
    }
    if (!best) return NULL;
    if (start) *start = RUN(m, best->value);
    return m->str + best->name;
}

void describe_address(uint64_t addr, char* out, size_t len) {
    extern char __start__[] __attribute__((visibility("hidden")));
    extern char __end__[] __attribute__((visibility("hidden")));
    Module* m = module_at(addr);
    if (m) snprintf(out, len, "%s+%#llx", m->name, (unsigned long long)(addr - m->base));
    else if (addr >= (uint64_t)__start__ && addr < (uint64_t)__end__)
        snprintf(out, len, "cordial+%#llx", (unsigned long long)(addr - (uint64_t)__start__));
    else snprintf(out, len, "%#llx", (unsigned long long)addr);
}

// A call to an import nothing answers lands here with its index in x16, and
// stops by name. Returning anything would be a stub that lies.
__attribute__((used, noreturn)) static void missing_import(uint64_t index, uint64_t from) {
    char at[96];
    describe_address(from, at, sizeof at);
    Module* m = module_at(from);
    fatal_("the engine called %s, which this port does not have. Called from %s",
           m && index < (uint64_t)m->missing_count ? m->missing[index] : "an unknown import", at);
}

__attribute__((naked, used)) static void missing_import_entry(void) {
    __asm__("mov x0, x16\n mov x1, x30\n b missing_import\n");
}

static uint64_t missing_address(Module* m, int i) {
    return m->base + m->lo + m->size - MISSING_PAGES * PAGE + (uint64_t)i * 16;
}

static void write_missing_stub(Module* m, int i) {
    uint32_t* p = (uint32_t*)(m->image + m->size - MISSING_PAGES * PAGE + (uint64_t)i * 16);
    uint64_t* target = (uint64_t*)(m->image + m->size - 8);
    *target = (uint64_t)missing_import_entry;
    uint32_t words = (uint32_t)((uint8_t*)target - (uint8_t*)(p + 1)) / 4;
    p[0] = 0xD2800010u | (uint32_t)i << 5;     // movz x16, #i
    p[1] = 0x58000011u | (words & 0x7FFFF) << 5;  // ldr x17, target
    p[2] = 0xD61F0220u;                        // br x17
    p[3] = 0xD503201Fu;                        // nop
}

typedef struct {
    Module* m;
    SymbolLookup lookup;
    uint64_t* resolved;  // by symbol index; 1 means not looked up yet
    uint64_t applied;
    bool failed;
} Relocator;

static uint64_t resolve(Relocator* r, uint32_t index) {
    Module* m = r->m;
    if (!index) return 0;
    if (index >= m->nsyms) {
        logf_("%s: symbol index %u is out of range", m->name, index);
        r->failed = true;
        return 0;
    }
    if (r->resolved[index] != 1) return r->resolved[index];
    const Sym* s = &m->sym[index];
    const char* name = m->str + s->name;
    uint64_t v = 0;
    if (s->shndx) {
        v = RUN(m, s->value);
    } else {
        for (Module* o = g_modules; o && !v; o = o->next) v = (uint64_t)module_symbol(o, name);
        if (!v) v = (uint64_t)r->lookup(name);
        if (!v && s->info >> 4 != 2) {  // a weak one may stay zero
            int i = m->missing_count;
            if (i >= MISSING_MAX) {
                logf_("%s: too many missing imports", m->name);
                r->failed = true;
                return 0;
            }
            if (s->info % 16 == 1) {
                // Data cannot be stubbed: it would be read, not called.
                logf_("%s: nothing answers the variable %s", m->name, name);
                r->failed = true;
            }
            m->missing[i] = name;
            m->missing_count++;
            write_missing_stub(m, i);
            v = missing_address(m, i);
        }
    }
    r->resolved[index] = v;
    return v;
}

static void relocate(Relocator* r, uint64_t offset, uint64_t info, int64_t addend) {
    Module* m = r->m;
    uint32_t type = (uint32_t)info;
    if (offset < m->lo || offset + 8 > m->lo + m->size) {
        logf_("%s: relocation at %#llx is outside the image", m->name, (unsigned long long)offset);
        r->failed = true;
        return;
    }
    uint64_t* where = AT(m, offset);
    switch (type) {
    case 0: return;
    case R_RELATIVE: *where = RUN(m, addend); break;
    case R_ABS64:
    case R_GLOB_DAT:
    case R_JUMP_SLOT: *where = resolve(r, info >> 32) + addend; break;
    default:
        logf_("%s: relocation type %u at %#llx is not supported", m->name, type, (unsigned long long)offset);
        r->failed = true;
        return;
    }
    r->applied++;
}

static int64_t sleb(const uint8_t** p, const uint8_t* end) {
    int64_t v = 0;
    int shift = 0;
    uint8_t b = 0;
    while (*p < end) {
        b = *(*p)++;
        v |= (int64_t)(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) break;
    }
    if (shift < 64 && (b & 0x40)) v |= -((int64_t)1 << shift);
    return v;
}

// Android's packed relocations: groups that share an offset delta, an info
// word or an addend.
static void relocate_packed(Relocator* r, const uint8_t* p, uint64_t size) {
    const uint8_t* end = p + size;
    if (size < 4 || memcmp(p, "APS2", 4)) {
        logf_("%s: packed relocations are not APS2", r->m->name);
        r->failed = true;
        return;
    }
    p += 4;
    int64_t left = sleb(&p, end);
    uint64_t offset = (uint64_t)sleb(&p, end), info = 0;
    int64_t addend = 0;
    while (left > 0 && p < end && !r->failed) {
        int64_t n = sleb(&p, end), flags = sleb(&p, end), delta = 0;
        if (flags & 2) delta = sleb(&p, end);
        if (flags & 1) info = (uint64_t)sleb(&p, end);
        if ((flags & 12) == 12) addend += sleb(&p, end);
        else if (!(flags & 8)) addend = 0;
        for (int64_t i = 0; i < n && !r->failed; i++) {
            offset += flags & 2 ? delta : sleb(&p, end);
            if (!(flags & 1)) info = (uint64_t)sleb(&p, end);
            if ((flags & 12) == 8) addend += sleb(&p, end);
            relocate(r, offset, info, addend);
        }
        left -= n;
    }
    if (left) {
        logf_("%s: packed relocations end %lld short", r->m->name, (long long)left);
        r->failed = true;
    }
}

static void relocate_relr(Relocator* r, const uint64_t* p, uint64_t count) {
    Module* m = r->m;
    uint64_t at = 0;
    for (uint64_t i = 0; i < count; i++) {
        uint64_t e = p[i];
        if (!(e & 1)) {
            at = e;
            *(uint64_t*)AT(m, at) += m->base;
            at += 8;
            r->applied++;
            continue;
        }
        for (int b = 0; b < 63; b++)
            if (e >> (b + 1) & 1) {
                *(uint64_t*)AT(m, at + b * 8) += m->base;
                r->applied++;
            }
        at += 63 * 8;
    }
}

static bool link_image(Module* m, SymbolLookup lookup) {
    const Dyn* dyn = NULL;
    for (int i = 0; i < m->phnum; i++) {
        if (m->ph[i].type == PT_DYNAMIC_) dyn = AT(m, m->ph[i].vaddr);
        if (m->ph[i].type == PT_TLS_ && m->ph[i].memsz) {
            // Bionic's ELF TLS is not implemented; the engine has none
            // (docs/vr/dynarmic-design.md, 1.3).
            logf_("%s: has a TLS segment, which is not supported", m->name);
            return false;
        }
    }
    if (!dyn) {
        logf_("%s: no dynamic section", m->name);
        return false;
    }
    uint64_t rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0, relr = 0, relrsz = 0, packed = 0, packedsz = 0;
    for (const Dyn* d = dyn; d->tag; d++) switch (d->tag) {
        case 2: pltrelsz = d->val; break;
        case 5: m->str = AT(m, d->val); break;
        case 6: m->sym = AT(m, d->val); break;
        case 7: rela = d->val; break;
        case 8: relasz = d->val; break;
        case 12: m->init = d->val; break;
        case 23: jmprel = d->val; break;
        case 25: m->init_array = d->val; break;
        case 27: m->init_count = d->val / 8; break;
        case 35: case 0x6fffe001: relrsz = d->val; break;
        case 36: case 0x6fffe000: relr = d->val; break;
        case 0x6ffffef5: m->gnu_hash = AT(m, d->val); break;
        case 0x60000011: packed = d->val; break;
        case 0x60000012: packedsz = d->val; break;
        case 22: logf_("%s: has text relocations", m->name); return false;
    }
    if (!m->sym || !m->str || !m->gnu_hash) {
        logf_("%s: no symbol table, or no GNU hash", m->name);
        return false;
    }
    m->nsyms = count_symbols(m->gnu_hash);
    // A library that exports nothing has no hash chains to count, only
    // imports; the string table follows the symbols in every linker's output.
    uint32_t span = (uint32_t)(((const uint8_t*)m->str - (const uint8_t*)m->sym) / sizeof(Sym));
    if ((const uint8_t*)m->str > (const uint8_t*)m->sym && m->nsyms < span && m->nsyms <= m->gnu_hash[1]) m->nsyms = m->gnu_hash[1] > span ? span : m->gnu_hash[1];

    Relocator r = {.m = m, .lookup = lookup};
    r.resolved = malloc(m->nsyms * sizeof *r.resolved);
    m->missing = calloc(MISSING_MAX, sizeof *m->missing);
    if (!r.resolved || !m->missing) {
        free(r.resolved);
        return false;
    }
    for (uint32_t i = 0; i < m->nsyms; i++) r.resolved[i] = 1;

    if (relr) relocate_relr(&r, AT(m, relr), relrsz / 8);
    if (packed) relocate_packed(&r, AT(m, packed), packedsz);
    const Rela* t = rela ? AT(m, rela) : NULL;
    for (uint64_t i = 0; t && i < relasz / sizeof *t && !r.failed; i++) relocate(&r, t[i].offset, t[i].info, t[i].addend);
    t = jmprel ? AT(m, jmprel) : NULL;
    for (uint64_t i = 0; t && i < pltrelsz / sizeof *t && !r.failed; i++) relocate(&r, t[i].offset, t[i].info, t[i].addend);
    free(r.resolved);
    logf_("%s: %llu relocations, %u symbols, %d imports unanswered", m->name, (unsigned long long)r.applied, m->nsyms,
          m->missing_count);
    for (int i = 0; i < m->missing_count; i++) logf_("    missing: %s", m->missing[i]);
    return !r.failed;
}

static bool protect(Module* m) {
    Handle self = envGetOwnProcessHandle();
    uint64_t run = m->base + m->lo;
    Result rc = svcMapProcessCodeMemory(self, run, (uint64_t)m->image, m->size);
    if (R_FAILED(rc)) {
        logf_("%s: svcMapProcessCodeMemory: %#x", m->name, rc);
        return false;
    }
    uint64_t pages = m->size / PAGE;
    uint8_t* flags = calloc(1, pages);
    if (!flags) return false;
    for (int i = 0; i < m->phnum; i++) {
        const Phdr* p = &m->ph[i];
        if (p->type != PT_LOAD_) continue;
        for (uint64_t a = ALIGN_DOWN(p->vaddr, PAGE); a < p->vaddr + p->memsz; a += PAGE) flags[(a - m->lo) / PAGE] |= p->flags;
    }
    for (int i = 0; i < MISSING_PAGES; i++) flags[pages - 1 - i] = F_R | F_X;
    bool ok = true;
    for (uint64_t p = 0; p < pages && ok;) {
        uint64_t q = p + 1;
        while (q < pages && flags[q] == flags[p]) q++;
        uint32_t perm = flags[p] & F_X ? Perm_Rx : flags[p] & F_W ? Perm_Rw : flags[p] & F_R ? Perm_R : Perm_None;
        if ((flags[p] & (F_W | F_X)) == (F_W | F_X)) {
            logf_("%s: a page is both code and data", m->name);
            ok = false;
        } else {
            rc = svcSetProcessMemoryPermission(self, run + p * PAGE, (q - p) * PAGE, perm);
            if (R_FAILED(rc)) {
                logf_("%s: svcSetProcessMemoryPermission(%u): %#x", m->name, perm, rc);
                ok = false;
            }
        }
        p = q;
    }
    free(flags);
    // RELRO pages were made writable above, which made them data; so it is the
    // data call that seals them.
    for (int i = 0; i < m->phnum && ok; i++) {
        if (m->ph[i].type != PT_RELRO_) continue;
        uint64_t a = ALIGN_DOWN(m->ph[i].vaddr, PAGE), b = ALIGN_DOWN(m->ph[i].vaddr + m->ph[i].memsz, PAGE);
        if (b > a) rc = svcSetMemoryPermission((void*)RUN(m, a), b - a, Perm_R);
        if (b > a && R_FAILED(rc)) logf_("%s: RELRO stays writable: %#x", m->name, rc);
    }
    return ok;
}

Module* module_load(const char* path, SymbolLookup lookup) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        logf_("cannot open %s", path);
        return NULL;
    }
    Module* m = calloc(1, sizeof *m);
    Ehdr eh;
    const char* why = NULL;
    if (fread(&eh, sizeof eh, 1, f) != 1 || memcmp(eh.ident, "\177ELF\2\1", 6)) why = "not a 64-bit ELF file";
    else if (eh.machine != 183) why = "not an arm64 library; take lib/arm64-v8a from the APK";
    else if (eh.type != 3 || eh.phentsize != sizeof(Phdr) || eh.phnum > 64) why = "not a shared library";
    if (why) goto fail;

    const char* slash = strrchr(path, '/');
    snprintf(m->name, sizeof m->name, "%s", slash ? slash + 1 : path);
    snprintf(m->path, sizeof m->path, "%s", path);
    guest_visible_path(path, m->shown, sizeof m->shown);
    m->phnum = eh.phnum;
    m->ph = calloc(eh.phnum, sizeof(Phdr));
    if (!m->ph || fseek(f, eh.phoff, SEEK_SET) || fread(m->ph, sizeof(Phdr), eh.phnum, f) != eh.phnum) {
        why = "cannot read its program headers";
        goto fail;
    }
    uint64_t lo = UINT64_MAX, hi = 0;
    for (int i = 0; i < m->phnum; i++) {
        const Phdr* p = &m->ph[i];
        if (p->type != PT_LOAD_) continue;
        if (p->filesz > p->memsz || p->vaddr + p->memsz < p->vaddr || p->vaddr + p->memsz > 0x40000000) {
            why = "a segment does not make sense";
            goto fail;
        }
        if (p->vaddr < lo) lo = p->vaddr;
        if (p->vaddr + p->memsz > hi) hi = p->vaddr + p->memsz;
    }
    if (hi <= lo) {
        why = "it has nothing to load";
        goto fail;
    }
    m->lo = ALIGN_DOWN(lo, PAGE);
    m->size = ALIGN_UP(hi, PAGE) - m->lo + MISSING_PAGES * PAGE;
    m->image = memalign(PAGE, m->size);
    if (!m->image) {
        logf_("%s needs %llu MB in one piece", m->name, (unsigned long long)(m->size >> 20));
        why = "out of memory; start from a game, not the album";
        goto fail;
    }
    memset(m->image, 0, m->size);
    for (int i = 0; i < m->phnum; i++) {
        const Phdr* p = &m->ph[i];
        if (p->type != PT_LOAD_ || !p->filesz) continue;
        if (fseek(f, p->offset, SEEK_SET) || fread(AT(m, p->vaddr), 1, p->filesz, f) != p->filesz) {
            why = "the file is cut short";
            goto fail;
        }
    }
    virtmemLock();
    void* va = virtmemFindCodeMemory(m->size, PAGE);
    if (va) m->rv = virtmemAddReservation(va, m->size);
    virtmemUnlock();
    if (!m->rv) {
        why = "no address space";
        goto fail;
    }
    m->base = (uint64_t)va - m->lo;
    if (!link_image(m, lookup) || !protect(m)) {
        why = "see above";
        goto fail;
    }
    fclose(f);
    // Reads go through the running address from here on: the image is locked.
    uint64_t shift = m->base + m->lo - (uint64_t)m->image;
    m->sym = (const Sym*)((uint64_t)m->sym + shift);
    m->str = (const char*)((uint64_t)m->str + shift);
    m->gnu_hash = (const uint32_t*)((uint64_t)m->gnu_hash + shift);
    for (int i = 0; i < m->missing_count; i++) m->missing[i] += shift;
    m->next = g_modules;
    g_modules = m;
    logf_("%s: loaded at %#llx, %llu KB", m->name, (unsigned long long)m->base, (unsigned long long)(m->size >> 10));
    return m;

fail:
    logf_("cannot load %s: %s", path, why);
    fclose(f);
    // The image is not freed: once aliased its pages are locked, and a failed
    // load ends the run anyway.
    return NULL;
}

void module_run_constructors(Module* m) {
    static char* argv[] = {"cordial", NULL};
    extern char** environ;
    typedef void (*Init)(int, char**, char**);
    if (m->init) ((Init)RUN(m, m->init))(1, argv, environ);
    const uint64_t* a = (const uint64_t*)RUN(m, m->init_array);
    for (uint64_t i = 0; i < m->init_count; i++) {
        if (!a[i] || a[i] == UINT64_MAX) continue;
        ((Init)a[i])(1, argv, environ);
    }
    logf_("%s: %llu constructors ran", m->name, (unsigned long long)m->init_count);
}

typedef struct {
    uint64_t addr;
    const char* name;
    const Phdr* phdr;
    uint16_t phnum;
    uint64_t adds, subs;
    size_t tls_modid;
    void* tls_data;
} PhdrInfo;

// How the unwinder linked into the engine finds its .eh_frame_hdr, and so how
// its C++ exceptions work. Nothing is registered with this program's own
// unwinder: the engine imports no _Unwind_* and does not use it.
int module_iterate_phdr(PhdrCallback cb, void* data) {
    uint64_t n = 0;
    for (Module* m = g_modules; m; m = m->next) n++;
    for (Module* m = g_modules; m; m = m->next) {
        // dladdr and the unwinder read this name; it is the one /proc/self/maps
        // gives.
        PhdrInfo info = {m->base, m->shown, m->ph, (uint16_t)m->phnum, n, 0, 0, NULL};
        int r = cb(&info, sizeof info, data);
        if (r) return r;
    }
    return 0;
}
