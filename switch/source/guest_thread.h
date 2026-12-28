// Bionic's pthread, on Horizon's threads.
#pragma once
#include "witchbrew.h"

typedef uint64_t g_pthread_t;
typedef int g_key_t;
typedef struct { int32_t w[10]; } g_mutex_t;
typedef struct { int32_t w[12]; } g_cond_t;
typedef struct { int32_t w[14]; } g_rwlock_t;
typedef struct { uint32_t w[4]; } g_sem_t;
typedef struct {
    uint32_t flags;
    void* stack_base;
    size_t stack_size, guard_size;
    int32_t policy, priority;
    char reserved[16];
} g_attr_t;
_Static_assert(sizeof(g_attr_t) == 56, "bionic pthread_attr_t");

int g_pthread_create(g_pthread_t* out, const g_attr_t* attr, void* (*fn)(void*), void* arg);
int g_pthread_join(g_pthread_t t, void** ret);
int g_pthread_detach(g_pthread_t t);
void g_pthread_exit(void* ret) __attribute__((noreturn));
g_pthread_t g_pthread_self(void);
int g_pthread_equal(g_pthread_t a, g_pthread_t b);
int g_pthread_setname_np(g_pthread_t t, const char* name);
int g_pthread_getname_np(g_pthread_t t, char* out, size_t len);
int g_pthread_getattr_np(g_pthread_t t, g_attr_t* a);
int g_pthread_getschedparam(g_pthread_t t, int* policy, int* param);
int g_pthread_setschedparam(g_pthread_t t, int policy, const int* param);
int g_pthread_kill(g_pthread_t t, int sig);
int g_pthread_attr_init(g_attr_t* a);
int g_pthread_attr_destroy(g_attr_t* a);
int g_pthread_attr_setdetachstate(g_attr_t* a, int s);
int g_pthread_attr_setstacksize(g_attr_t* a, size_t n);
int g_pthread_attr_getstack(const g_attr_t* a, void** base, size_t* size);
int g_pthread_attr_setschedparam(g_attr_t* a, const int* param);
int g_pthread_mutexattr_init(int64_t* a);
int g_pthread_mutexattr_destroy(int64_t* a);
int g_pthread_mutexattr_settype(int64_t* a, int type);
int g_pthread_mutex_init(g_mutex_t* m, const int64_t* a);
int g_pthread_mutex_destroy(g_mutex_t* m);
int g_pthread_mutex_lock(g_mutex_t* m);
int g_pthread_mutex_trylock(g_mutex_t* m);
int g_pthread_mutex_unlock(g_mutex_t* m);
int g_pthread_condattr_init(int64_t* a);
int g_pthread_condattr_destroy(int64_t* a);
int g_pthread_condattr_setclock(int64_t* a, int clock);
int g_pthread_cond_init(g_cond_t* c, const int64_t* a);
int g_pthread_cond_destroy(g_cond_t* c);
int g_pthread_cond_signal(g_cond_t* c);
int g_pthread_cond_broadcast(g_cond_t* c);
int g_pthread_cond_wait(g_cond_t* c, g_mutex_t* m);
int g_pthread_cond_timedwait(g_cond_t* c, g_mutex_t* m, const struct timespec* ts);
int g_pthread_rwlock_init(g_rwlock_t* l, const void* a);
int g_pthread_rwlock_destroy(g_rwlock_t* l);
int g_pthread_rwlock_rdlock(g_rwlock_t* l);
int g_pthread_rwlock_wrlock(g_rwlock_t* l);
int g_pthread_rwlock_unlock(g_rwlock_t* l);
int g_pthread_once(int* once, void (*fn)(void));
int g_pthread_key_create(g_key_t* k, void (*dtor)(void*));
int g_pthread_key_delete(g_key_t k);
void* g_pthread_getspecific(g_key_t k);
int g_pthread_setspecific(g_key_t k, const void* v);
int g_sem_init(g_sem_t* s, int shared, unsigned v);
int g_sem_destroy(g_sem_t* s);
int g_sem_post(g_sem_t* s);
int g_sem_wait(g_sem_t* s);
int g_cxa_thread_atexit_impl(void (*fn)(void*), void* obj, void* dso);

// Linux's clocks, by Linux's numbers. False for one Horizon does not keep.
bool guest_clock(int clock, struct timespec* out);
