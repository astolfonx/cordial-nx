// Shared declarations for Witchbrew on Horizon. See docs/switch.md.
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <switch.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WITCHBREW_DIR "sdmc:/switch/witchbrew"
#define PAGE 0x1000ull
#define ALIGN_UP(x, a) (((uint64_t)(x) + (a) - 1) & ~((uint64_t)(a) - 1))
#define ALIGN_DOWN(x, a) ((uint64_t)(x) & ~((uint64_t)(a) - 1))

// Set by `build.sh --emulator`, for Eden and other descendants of yuzu. They
// start an NRO themselves, so there is no homebrew loader, and they never run
// the program's exception handler. See "Emulator" in docs/switch.md.
#ifdef WITCHBREW_EMULATOR
enum { EMULATOR = 1 };
#else
enum { EMULATOR = 0 };
#endif

// The process, for the calls that map code. hbloader passes a handle; Eden
// passes none, but takes the pseudo-handle, which a console does not.
static inline Handle own_process(void) {
    Handle h = envGetOwnProcessHandle();
    return EMULATOR && h == INVALID_HANDLE ? CUR_PROCESS_HANDLE : h;
}

// ---- log.c
void log_open(void);
void log_close(void);
void logf_(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logv_(const char* fmt, va_list ap);
FILE* log_file(void);
// Gives the screen up to EGL; fatal_ then uses the system's error dialog.
void log_leave_screen(void);
void fatal_(const char* fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

// ---- elf_load.c
typedef struct Module Module;
typedef void* (*SymbolLookup)(const char* name);

Module* module_load(const char* path, SymbolLookup lookup);
void module_run_constructors(Module* m);
void* module_symbol(const Module* m, const char* name);
const char* module_path(const Module* m);
// The path the engine sees for it.
const char* module_shown(const Module* m);
Module* module_named(const char* file);
const char* module_name(const Module* m);
uint64_t module_base(const Module* m);
// The loaded module containing `addr`, or NULL.
Module* module_at(uint64_t addr);
// The nearest exported symbol at or below `addr`; NULL when there is none.
const char* module_nearest(const Module* m, uint64_t addr, uint64_t* start);
typedef int (*PhdrCallback)(void* info, size_t size, void* data);
int module_iterate_phdr(PhdrCallback cb, void* data);
// "name+0xoffset", for logs.
void describe_address(uint64_t addr, char* out, size_t len);

// ---- vmem.c: mmap for the engine. Errors come back as -Linux errno.
void vmem_init(void);
int64_t vmem_mmap(uint64_t addr, uint64_t len, int prot, int flags, int fd, int64_t off);
int64_t vmem_munmap(uint64_t addr, uint64_t len);
int64_t vmem_mprotect(uint64_t addr, uint64_t len, int prot);
int64_t vmem_madvise(uint64_t addr, uint64_t len, int advice);
int64_t vmem_mremap(uint64_t addr, uint64_t old_len, uint64_t new_len, int flags);
// Backs the page at `addr` if it belongs to a reservation that allows `need`,
// PROT_* bits. True when the faulting instruction may be retried.
bool vmem_fault(uint64_t addr, int need);
// Backs a range before the kernel or a service reads it: they fail on a
// reserved page instead of faulting.
void vmem_touch(const void* p, size_t len);
// The run of equal pages at `addr`, if a reservation holds it. `mapped` is
// false for pages the engine has given back.
bool vmem_query(uint64_t addr, uint64_t* end, int* prot, bool* mapped);
// The base of the first reservation above `addr`, or UINT64_MAX.
uint64_t vmem_next(uint64_t addr);
void vmem_stats(uint64_t* reserved, uint64_t* committed);

// ---- guest_thread.c
typedef struct GuestThread GuestThread;
// Gives the calling thread a bionic TLS block, if it has none.
GuestThread* guest_attach(void);
int guest_tid(void);
int* guest_errno(void);  // the engine's errno, Linux numbering
extern uint64_t guest_stack_chk_guard;

// ---- guest_syscall.c: Linux arm64 numbering, kernel-style result.
int64_t guest_syscall(uint64_t nr, const uint64_t a[6]);
int64_t guest_futex(uint32_t* addr, int op, uint32_t val, const struct timespec* ts, uint32_t* addr2, uint32_t val3);
int guest_uname(void* out);
int guest_sysinfo(void* out);
int64_t guest_prctl(int op, uint64_t arg);

// ---- files.c
// Where a path the engine names lives on the SD card. False when it does not
// fit. /proc, /sys and /dev are not files and are answered by k_open.
bool guest_path(const char* path, char* out, size_t len);
// The name the engine sees for a file this port loaded.
void guest_visible_path(const char* sd, char* out, size_t len);
void files_make_dirs(void);
int linux_errno(int newlib_errno);
// `/proc/self/maps`, from the kernel's own map. malloc'd.
char* proc_maps(size_t* len);

// ---- imports.c
void* import_lookup(const char* name);
int import_count(void);

// ---- android.c: libandroid, libmediandk, libOpenSLES, libEGL, libGLESv2
void* android_lookup(const char* name);
void* media_lookup(const char* name);  // media.c
bool android_looper_prepare(void);
void android_looper_poll(int timeout_ms);

// ---- jni_vm.cpp
void* jni_create_vm(void);
int jni_call_onload(void* fn, char* err, size_t err_len);
void jni_dump_classes(const char* path);

// ---- start.cpp: everything after JNI_OnLoad. Does not return.
void start_engine(Module* engine) __attribute__((noreturn));

// ---- exception.c
extern bool exception_saw_blank_svc;

#ifdef __cplusplus
}
#endif
