// Lives. A patient only runs while the medic is holding it: life_run() steps
// into ring 3, and a request, a crash or the clock brings us back.
//
// boltkernel stays as it is. It already calls proc_fault_kill() when a
// program crashes, so we answer that call, and we swap the saved registers
// in place instead of switching stacks.
#include "medic.h"
#include "gdt.h"
#include "vmm.h"
#include "mm.h"
#include "io.h"
#include "elf.h"
#include "string.h"
#include "kprintf.h"

#define V_GATE   0x70                   // int 0x70: a patient wants something
#define V_ENTER  0x71                   // int 0x71: the medic steps in
#define STACK_TOP 0x3F000000ull         // one page directory covers it all
#define STACK_PAGES 16
#define BRK_MAX  (4u << 20)

enum { OP_NEXT, OP_REPLY, OP_BRK, OP_LOG, OP_DIE };

static life_t lives[MAX_LIVES];
static life_t *running;
static struct registers home;           // the medic, while it's away
static _Alignas(16) uint8_t home_fx[512];
static uint8_t *fx_now = home_fx;
static int      slice;
static int      why;
uint64_t        fault_tsc;

__attribute__((target("no-sse"))) void fpu_save_current(void)    { __asm__ volatile("fxsave (%0)"  :: "r"(fx_now) : "memory"); }
__attribute__((target("no-sse"))) void fpu_restore_current(void) { __asm__ volatile("fxrstor (%0)" :: "r"(fx_now) : "memory"); }

static void enter(struct registers *r) {
    if ((r->cs & 3) || !running) return;
    home = *r;
    *r = running->regs;
    fx_now = running->fx;
    vmm_switch(running->cr3);
}

static void leave(struct registers *r, int reason) {
    running->regs = *r;
    running->regs.rflags = (r->rflags & 0x8D5) | 0x202;
    vmm_switch(vmm_kernel_pml4());
    fx_now = home_fx;
    *r = home;
    running = 0;
    why = reason;
}

static void die(struct registers *r, int fault, uint64_t addr) {
    fault_tsc = rdtsc();
    running->fault = fault;
    running->fault_addr = addr;
    running->fault_err = r->err_code;
    leave(r, W_FAULT);
}

// ---- what boltkernel calls
struct proc;
struct proc *sched_current_proc(void) { return (struct proc *)running; }

struct registers *proc_fault_kill(struct registers *r) {
    uint64_t at = read_cr2();
    if (r->int_no == 14 && (r->err_code & 3) == 3 && space_unshare(running->cr3, at)) return r;
    if (r->int_no == 14 && at < STACK_TOP - STACK_PAGES * 4096 && at > STACK_TOP - (STACK_PAGES + 16) * 4096) {
        die(r, F_STACK, at);
        return r;
    }
    die(r, r->int_no ? (int)r->int_no : F_DIV, r->int_no == 14 ? at : 0);
    return r;
}

static struct registers *on_tick(struct registers *r) {
    if (running && (r->cs & 3) == 3) {
        running->ticks++;
        if (--slice <= 0) leave(r, W_SLICE);
    }
    return r;
}

static void gate(struct registers *r) {
    if ((r->cs & 3) != 3 || !running) return;
    life_t *l = running;
    uint64_t a = r->rdi, b = r->rsi;
    switch (r->rax) {
    case OP_NEXT:
        l->want = a; l->want_cap = b; l->idle = 1;
        leave(r, W_IDLE);
        return;
    case OP_REPLY: {
        uint32_t n = b > REP_MAX - l->rep_len ? REP_MAX - l->rep_len : (uint32_t)b;
        if (space_read(l->cr3, a, l->rep + l->rep_len, n) != 0) { die(r, 14, a); return; }
        l->rep_len += n;
        r->rax = n;
        return;
    }
    case OP_BRK: {
        r->rax = l->brk;
        if (a <= l->brk || a > l->brk0 + BRK_MAX) return;
        for (uint64_t v = (l->brk + 4095) & ~4095ull; v < a; v += 4096)
            if (space_map(l->cr3, v, 1, 0) != 0) return;
        r->rax = l->brk = a;
        return;
    }
    case OP_LOG: return;
    case OP_DIE: {
        uint32_t n = 0;
        while (n < sizeof l->words - 1 && space_read(l->cr3, b + n, &l->words[n], 1) == 0 && l->words[n]) n++;
        l->words[n] = 0;
        die(r, a == 1 ? F_SMASH : F_HEAP, 0);
        return;
    }
    default: die(r, F_TALK, 0);
    }
}

// ---- lives
void lives_init(void) {
    struct { uint16_t lim; uint64_t base; } __attribute__((packed)) idtr;
    __asm__ volatile("sidt %0" : "=m"(idtr));
    ((uint8_t *)idtr.base)[V_GATE * 16 + 5] = 0xEE;     // ring 3 may ring this one
    msi_install(V_GATE, gate);
    msi_install(V_ENTER, enter);
    irq_set_tick_hook(on_tick);

    uint32_t a = 0x80000001, d, lo, hi;                 // data pages don't run
    __asm__ volatile("cpuid" : "+a"(a), "=d"(d) :: "ebx", "ecx");
    if (d >> 20 & 1) {
        __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080));
        __asm__ volatile("wrmsr" :: "c"(0xC0000080), "a"(lo | 1 << 11), "d"(hi));
    }
}

int lives_used(void) {
    int n = 0;
    for (int i = 0; i < MAX_LIVES; i++) n += lives[i].used;
    return n;
}

static life_t *slot(void) {
    for (int i = 0; i < MAX_LIVES; i++)
        if (!lives[i].used) { memset(&lives[i], 0, sizeof lives[i]); lives[i].used = 1; return &lives[i]; }
    return 0;
}

void life_drop(life_t *l) {
    if (!l || !l->used) return;
    space_drop(l->cr3);
    l->used = 0;
}

life_t *life_clone(life_t *l) {
    life_t *n = slot();
    if (!n) return 0;
    memcpy(n, l, offsetof(life_t, rep));
    n->fault = 0; n->rep_len = 0; n->words[0] = 0;
    n->cr3 = space_clone(l->cr3);
    if (!n->cr3) { n->used = 0; return 0; }
    return n;
}

life_t *life_born(const uint8_t *elf, uint32_t size) {
    const Elf64_Ehdr *h = (const Elf64_Ehdr *)elf;
    if (size < sizeof *h || memcmp(elf, "\177ELF\2\1", 6) || h->e_machine != EM_X86_64 ||
        h->e_phentsize != sizeof(Elf64_Phdr) || h->e_phoff > size ||
        (uint64_t)h->e_phnum * sizeof(Elf64_Phdr) > size - h->e_phoff) return 0;
    life_t *l = slot();
    if (!l) return 0;
    if (!(l->cr3 = space_new())) { l->used = 0; return 0; }

    uint64_t top = 0;
    const Elf64_Phdr *p = (const Elf64_Phdr *)(elf + h->e_phoff);
    for (int i = 0; i < h->e_phnum; i++, p++) {
        if (p->p_type != PT_LOAD || !p->p_memsz) continue;
        if (p->p_filesz > p->p_memsz || p->p_offset > size || p->p_filesz > size - p->p_offset ||
            p->p_vaddr < 0x100000 || p->p_vaddr > 0x8000000 || p->p_memsz > 0x400000) goto bad;
        uint64_t end = p->p_vaddr + p->p_memsz;
        for (uint64_t v = p->p_vaddr & ~4095ull; v < end; v += 4096)
            if (space_map(l->cr3, v, p->p_flags & PF_W, p->p_flags & PF_X) != 0) goto bad;
        if (space_poke(l->cr3, p->p_vaddr, elf + p->p_offset, (uint32_t)p->p_filesz) != 0) goto bad;
        if (end > top) top = end;
    }
    if (!top) goto bad;
    for (int i = 1; i <= STACK_PAGES; i++)
        if (space_map(l->cr3, STACK_TOP - i * 4096ull, 1, 0) != 0) goto bad;
    l->brk0 = l->brk = (top + 4095) & ~4095ull;
    l->regs.rip = h->e_entry;
    l->regs.cs = 0x23; l->regs.ss = 0x1B; l->regs.rflags = 0x202;
    l->regs.rsp = STACK_TOP - 64;
    l->fx[0] = 0x7F; l->fx[1] = 0x03; l->fx[24] = 0x80; l->fx[25] = 0x1F;
    return l;
bad:
    life_drop(l);
    return 0;
}

int life_run(life_t *l, int ms) {
    slice = ms;
    running = l;
    why = 0;
    __asm__ volatile("int $0x71" ::: "memory", "cc");
    return why;
}

// Hand it a request. It has been standing in next_request() waiting for one.
void life_ask(life_t *l, const char *req, uint32_t len) {
    if (len + 1 > l->want_cap) len = l->want_cap ? (uint32_t)l->want_cap - 1 : 0;
    space_write(l->cr3, l->want, req, len);
    space_write(l->cr3, l->want + len, "", 1);
    l->regs.rax = len;
    l->rep_len = 0; l->ticks = 0; l->idle = 0; l->fault = 0; l->words[0] = 0;
}

const char *fault_name(int f) {
    switch (f) {
    case F_DIV: return "divided by zero";
    case 1:  return "stepped on a trap";
    case 3:  return "hit a breakpoint";
    case 6:  return "ran an instruction that isn't one";
    case 13: return "used a pointer that can't exist";
    case 14: return "touched memory it doesn't have";
    case F_SMASH: return "wrote past the end of a stack buffer";
    case F_HEAP:  return "damaged its heap";
    case F_HANG:  return "never came back";
    case F_STACK: return "ran out of stack";
    case F_TALK:  return "asked for something that doesn't exist";
    }
    return "died of something new";
}
