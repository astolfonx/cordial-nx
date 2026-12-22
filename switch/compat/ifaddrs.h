// <ifaddrs.h> for native/unanswered_classes.cpp; jni_vm.cpp implements it with
// the console's one address, from nifm.
#pragma once
#include <sys/socket.h>
struct ifaddrs {
    struct ifaddrs* ifa_next;
    char* ifa_name;
    unsigned int ifa_flags;
    struct sockaddr* ifa_addr;
    struct sockaddr* ifa_netmask;
};
#ifdef __cplusplus
extern "C" {
#endif
int getifaddrs(struct ifaddrs** out);
void freeifaddrs(struct ifaddrs* list);
#ifdef __cplusplus
}
#endif
