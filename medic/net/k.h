// ThunderOS's drivers think they live in ThunderOS. This is as much of it as they need to keep thinking that.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "mm.h"
#include "io.h"
#include "interrupts.h"
#include "kprintf.h"
#include "string.h"
#include "stdio.h"
#include "kheap.h"
#include "timeout.h"
#include "keyboard.h"

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t i16; typedef int32_t i32; typedef int64_t i64;

#define ARRLEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a < _b ? _a : _b; })
#define MAX(a, b) ({ __typeof__(a) _a = (a); __typeof__(b) _b = (b); _a > _b ? _a : _b; })
#define PG_UP(x) (((u64)(x) + 4095ull) & ~4095ull)

enum { ENOENT = 2, EIO = 5, EAGAIN = 11, ENOMEM = 12, EBUSY = 16, ENODEV = 19, EINVAL = 22, EPROTO = 71, ETIMEDOUT = 110 };
#define IS_ERR(p) ((u64)(p) >= (u64)-4095)
#define ERR_PTR(e) ((void *)(long)(e))

// ---- tasks. They take turns with the main loop, and only let go when they wait. So there's nothing to lock
struct task { u64 rsp, wake; struct waitq *q; int live, woken; u8 *stack; const char *name; void (*fn)(void *); void *arg; };
struct waitq { char nothing; };
struct cpu { struct task *idle; };
extern struct task *cur;                        // 0: that's the main loop
static inline struct cpu *cpu(void) { static struct cpu c; return &c; }
struct task *task_new_kernel(void (*fn)(void *), void *arg, const char *name);
int  sleep_on(struct waitq *q, u64 deadline);   // 0: somebody woke it
#define sleep_till sleep_on
void sleep_for(u64 ns);
void wq_wake(struct waitq *q, u32 ev);
void tasks_step(void);
u64  now_ns(void);
#define bkl_mine() (cur != 0)
#define bkl_breath() sleep_for(0)
#define IO_OPEN() ((void)0)
#define IO_CLOSE() ((void)0)

void *kzalloc(u64 n);
#define big_alloc kmalloc
#define big_free kfree
void krand_bytes(void *b, u64 n);
void krand_stir(const void *b, u64 n);
void net_kick(void);

static inline u16 g16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static inline u32 g32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static inline void p16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }
static inline void p32(u8 *p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static inline void cpuid(u32 l, u32 s, u32 *a, u32 *b, u32 *c, u32 *d) { __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(l), "c"(s)); }

// ---- the only files there are: firmware, packed into the kernel
struct file { const u8 *b; long n; };
struct file *file_open(void *at, const char *path, u32 fl, u32 mode);
long file_kread(struct file *f, u64 off, void *b, u64 n);
void file_put(struct file *f);
