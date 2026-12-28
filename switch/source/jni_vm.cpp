// The Java side: Witchbrew's own (native/, over libjnivm), which needs only what
// newlib lacks filled in.
#include <execinfo.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <switch.h>
#include <unwind.h>

#include <cerrno>
#include <cstdlib>

extern "C" {
#include "witchbrew.h"

void* witchbrew_jni_create_vm();
int witchbrew_jni_call_onload(void* fn, char* err, size_t err_len);
int witchbrew_jni_dump_classes(const char* path);

void* jni_create_vm(void) { return witchbrew_jni_create_vm(); }

int jni_call_onload(void* fn, char* err, size_t err_len) {
    return witchbrew_jni_call_onload(fn, err, err_len);
}

void jni_dump_classes(const char* path) {
    if (int r = witchbrew_jni_dump_classes(path)) logf_("no class dump: %d", r);
}

namespace {
struct Frames {
    void** at;
    int n, max;
};
_Unwind_Reason_Code frame(_Unwind_Context* c, void* p) {
    auto f = static_cast<Frames*>(p);
    if (f->n == f->max) return _URC_END_OF_STACK;
    f->at[f->n++] = reinterpret_cast<void*>(_Unwind_GetIP(c));
    return _URC_NO_REASON;
}
}  // namespace

int backtrace(void** frames, int max) {
    Frames f{frames, 0, max};
    _Unwind_Backtrace(frame, &f);
    return f.n;
}

void backtrace_symbols_fd(void* const* frames, int n, int) {
    for (int i = 0; i < n; i++) logf_("    %p", frames[i]);
}

int gettid(void) {
    u64 id = 0;
    svcGetThreadId(&id, CUR_THREAD_HANDLE);
    return static_cast<int>(id);
}

int getifaddrs(struct ifaddrs** out) {
    struct One {
        struct ifaddrs i;
        struct sockaddr_in addr, mask;
    };
    static char name[] = "wlan0";
    *out = nullptr;
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return errno = EIO, -1;
    u32 addr = 0, mask = 0, gateway, dns1, dns2;
    Result rc = nifmGetCurrentIpConfigInfo(&addr, &mask, &gateway, &dns1, &dns2);
    nifmExit();
    if (R_FAILED(rc)) return 0;  // not connected: no interface is the answer
    auto one = static_cast<One*>(calloc(1, sizeof(One)));
    if (!one) return errno = ENOMEM, -1;
    one->addr.sin_family = one->mask.sin_family = AF_INET;
    one->addr.sin_addr.s_addr = addr;
    one->mask.sin_addr.s_addr = mask;
    one->i.ifa_name = name;
    one->i.ifa_flags = IFF_UP | IFF_RUNNING;
    one->i.ifa_addr = reinterpret_cast<sockaddr*>(&one->addr);
    one->i.ifa_netmask = reinterpret_cast<sockaddr*>(&one->mask);
    *out = &one->i;
    return 0;
}
void freeifaddrs(struct ifaddrs* list) { free(list); }
}
