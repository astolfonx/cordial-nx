// glibc's <execinfo.h> for native/jni_shim.cpp; jni_vm.cpp implements it.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
int backtrace(void** frames, int max);
void backtrace_symbols_fd(void* const* frames, int n, int fd);
int gettid(void);
#ifdef __cplusplus
}
#endif
