// GCC semantics: the generic functions accept plain objects.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef enum { memory_order_relaxed=0, memory_order_consume=1, memory_order_acquire=2, memory_order_release=3, memory_order_acq_rel=4, memory_order_seq_cst=5 } memory_order;
#define atomic_thread_fence(o) __atomic_thread_fence(o)
#define atomic_load_explicit(p,o) __extension__({ __typeof__(__extension__({ __typeof_unqual__(*(p)) t_; t_; })) v_; __atomic_load((__typeof__(v_)*)(p), &v_, o); v_; })
#define atomic_store_explicit(p,x,o) __extension__({ __typeof_unqual__(*(p)) v_=(x); __atomic_store((__typeof__(v_)*)(p), &v_, o); })
