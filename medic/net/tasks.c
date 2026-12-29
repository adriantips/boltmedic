// Drivers love to wait. Here they each get a stack to do that on, and the main loop goes on without them.
#include "k.h"
#define NTASK 24
#define STACK (128 * 1024)
#define EDGE 0x6D65646963ull

static struct task all[NTASK];
struct task *cur;
static u64 home;                                // the main loop's stack

// Flags go along too: whoever waits with interrupts off shouldn't switch them off for everybody.
void swap_stacks(u64 *save, u64 to);
__asm__(".text\nswap_stacks:\n"
        "pushfq; push %rbx; push %rbp; push %r12; push %r13; push %r14; push %r15\n"
        "mov %rsp, (%rdi); mov %rsi, %rsp\n"
        "pop %r15; pop %r14; pop %r13; pop %r12; pop %rbp; pop %rbx; popfq; ret\n");

u64 now_ns(void) { return now_us() * 1000; }
static void leave(struct task *t) { swap_stacks(&t->rsp, home); }

static void first(void) {
    struct task *t = cur;
    t->fn(t->arg);
    t->live = 0;
    leave(t);
    __builtin_unreachable();
}

struct task *task_new_kernel(void (*fn)(void *), void *arg, const char *name) {
    struct task *t = all;
    while (t < all + NTASK && t->live) t++;
    if (t == all + NTASK) { kprintf("[task] no room for %s\n", name); return 0; }
    if (!t->stack && !(t->stack = kmalloc(STACK))) return 0;
    u8 *s = t->stack; memset(t, 0, sizeof *t); t->stack = s;
    t->fn = fn; t->arg = arg; t->name = name; t->live = 1;
    *(u64 *)s = EDGE;
    u64 *sp = (u64 *)(((u64)s + STACK) & ~15ull);
    *--sp = 0; *--sp = (u64)first; *--sp = 0x202;        // return address, flags with interrupts on
    for (int i = 0; i < 6; i++) *--sp = 0;
    t->rsp = (u64)sp;
    return t;
}

int sleep_on(struct waitq *q, u64 deadline) {
    struct task *t = cur;
    if (!t) {                                   // the main loop doesn't sleep. At boot it may have to stand and wait
        u64 now = now_ns();
        if (deadline > now && deadline - now < 1000000000ull) delay_us((deadline - now) / 1000);
        return -ETIMEDOUT;
    }
    t->q = q; t->wake = deadline; t->woken = 0;
    leave(t);
    t->q = 0;
    return t->woken ? 0 : -ETIMEDOUT;
}
void sleep_for(u64 ns) { sleep_on(0, now_ns() + ns); }
void wq_wake(struct waitq *q, u32 ev) {
    (void)ev;
    for (struct task *t = all; t < all + NTASK; t++) if (t->live && t->q == q) t->woken = 1;
}

void tasks_step(void) {
    if (cur) return;
    for (struct task *t = all; t < all + NTASK; t++) {
        if (!t->live || (!t->woken && t->wake > now_ns())) continue;
        cur = t;
        swap_stacks(&home, t->rsp);
        cur = 0;
        if (*(u64 *)t->stack != EDGE) { kprintf("[task] %s ran off its stack\n", t->name); panic("a task ran off its stack"); }
    }
}
