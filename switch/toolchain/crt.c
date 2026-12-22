// What GCC's crti.o and devkitPro's newlib give a program, for clang and lld.
#include <time.h>
typedef void (*Fn)(void);
extern Fn __preinit_array_start[], __preinit_array_end[], __init_array_start[], __init_array_end[];
extern Fn __fini_array_start[], __fini_array_end[];
void _init(void) {}
void _fini(void) {}
void __libc_init_array(void) {
    for (Fn* f = __preinit_array_start; f < __preinit_array_end; f++) (*f)();
    for (Fn* f = __init_array_start; f < __init_array_end; f++) (*f)();
}
void __libc_fini_array(void) {
    for (Fn* f = __fini_array_end; f > __fini_array_start;) (*--f)();
}

// newlib declares this and does not define it; Mesa's c11 threads call it.
int timespec_get(struct timespec* ts, int base) {
    return ts && base == TIME_UTC && !clock_gettime(CLOCK_REALTIME, ts) ? base : 0;
}
