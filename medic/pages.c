// Pages with a reference count. Cloning a program copies its page tables and
// nothing else; whoever writes first gets a page of their own.
#include "medic.h"
#include "pmm.h"
#include "vmm.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"

#define SHARED    0x200ull              // a bit the CPU leaves to us
#define AMASK     0x000FFFFFFFFFF000ull
#define IDX(v, s) (((v) >> (s)) & 511)
#define T(e)      ((uint64_t *)P2V((e) & AMASK))

static uint16_t *refs;
static uint32_t  stash[2048];           // free frames, so nobody searches a bitmap
static int       nstash;

static uint64_t frame(void) {
    return nstash ? (uint64_t)stash[--nstash] << 12 : pmm_alloc_frame();
}
static void unframe(uint64_t f) {
    if (nstash < 2048) stash[nstash++] = (uint32_t)(f >> 12);
    else pmm_free_frame(f);
}
static uint64_t frame0(void) {
    uint64_t f = frame();
    if (f) memset(P2V(f), 0, PAGE_SIZE);
    return f;
}
static void put(uint64_t f) { if (--refs[f >> 12] == 0) unframe(f); }

uint64_t pages_free(void) { return pmm_free_count() + (uint64_t)nstash; }

void pages_init(void) {
    uint64_t bytes = pmm_total_count() * 2;
    uint64_t at = pmm_alloc_contig((bytes + PAGE_SIZE - 1) / PAGE_SIZE);
    if (!at) panic("no room to count pages");
    refs = P2V(at);
    memset(refs, 0, bytes);
}

uint64_t space_new(void) {
    uint64_t c = frame0();
    if (!c) return 0;
    uint64_t *k = P2V(vmm_kernel_pml4());
    T(c)[256] = k[256]; T(c)[257] = k[257]; T(c)[511] = k[511];
    return c;
}

static uint64_t *pte(uint64_t cr3, uint64_t va, int make) {
    if (va >> 47) return 0;
    uint64_t *t = P2V(cr3);
    for (int s = 39; s > 12; s -= 9) {
        uint64_t *e = &t[IDX(va, s)];
        if (!(*e & PTE_PRESENT)) {
            if (!make) return 0;
            uint64_t f = frame0();
            if (!f) return 0;
            *e = f | PTE_PRESENT | PTE_WRITE | PTE_USER;
        }
        t = T(*e);
    }
    return &t[IDX(va, 12)];
}

int space_map(uint64_t cr3, uint64_t va, int write, int exec) {
    uint64_t *e = pte(cr3, va, 1);
    if (!e) return -1;
    if (*e & PTE_PRESENT) return 0;
    uint64_t f = frame0();
    if (!f) return -1;
    refs[f >> 12] = 1;
    *e = f | PTE_PRESENT | PTE_USER | (write ? PTE_WRITE : 0) | (exec ? 0 : PTE_NX);
    return 0;
}

static uint64_t clone_level(uint64_t phys, int level) {
    uint64_t f = frame0();
    if (!f) return 0;
    uint64_t *from = P2V(phys), *to = P2V(f);
    for (int i = 0; i < 512; i++) {
        uint64_t e = from[i];
        if (!(e & PTE_PRESENT)) continue;
        if (level) {
            uint64_t c = clone_level(e & AMASK, level - 1);
            if (!c) continue;           // out of memory shows up as a fault later
            to[i] = c | (e & ~AMASK);
        } else {
            if (e & PTE_WRITE) from[i] = e = (e & ~PTE_WRITE) | SHARED;
            to[i] = e;
            refs[(e & AMASK) >> 12]++;
        }
    }
    return f;
}

// The original's writable pages turn read-only too. It isn't running, and
// entering it reloads cr3, so there's nothing stale to flush.
uint64_t space_clone(uint64_t cr3) {
    uint64_t c = space_new();
    if (!c) return 0;
    uint64_t *from = P2V(cr3), *to = P2V(c);
    for (int i = 0; i < 256; i++) {
        if (!(from[i] & PTE_PRESENT)) continue;
        uint64_t n = clone_level(from[i] & AMASK, 2);
        if (n) to[i] = n | (from[i] & ~AMASK);
    }
    return c;
}

static void drop_level(uint64_t phys, int level) {
    uint64_t *t = P2V(phys);
    for (int i = 0; i < 512; i++) {
        if (!(t[i] & PTE_PRESENT)) continue;
        if (level) drop_level(t[i] & AMASK, level - 1);
        else put(t[i] & AMASK);
    }
    unframe(phys);
}

void space_drop(uint64_t cr3) {
    if (!cr3) return;
    uint64_t *t = P2V(cr3);
    for (int i = 0; i < 256; i++)
        if (t[i] & PTE_PRESENT) drop_level(t[i] & AMASK, 2);
    unframe(cr3);
}

static int own(uint64_t *e, int force) {
    if (!(*e & SHARED) && !force) return 0;
    uint64_t f = *e & AMASK;
    if (refs[f >> 12] > 1) {
        uint64_t n = frame();
        if (!n) return 0;
        memcpy(P2V(n), P2V(f), PAGE_SIZE);
        refs[n >> 12] = 1;
        put(f);
        *e = n | (*e & ~AMASK);
    }
    if (*e & SHARED) *e = (*e & ~SHARED) | PTE_WRITE;
    return 1;
}

int space_unshare(uint64_t cr3, uint64_t va) {
    uint64_t *e = pte(cr3, va, 0);
    if (!e || !(*e & PTE_PRESENT) || !own(e, 0)) return 0;
    __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory");
    return 1;
}

// The medic never follows a patient's pointer. It looks the page up.
static int walk(uint64_t cr3, uint64_t va, uint8_t *b, uint32_t n, int how) {
    while (n) {
        uint64_t *e = pte(cr3, va, 0);
        if (!e || !(*e & PTE_PRESENT) || !(*e & PTE_USER)) return -1;
        if (how == 1 && !(*e & (PTE_WRITE | SHARED))) return -1;
        if (how == 1) own(e, 0);
        if (how == 2) own(e, 1);
        uint32_t off = va & 4095, k = 4096 - off < n ? 4096 - off : n;
        uint8_t *p = (uint8_t *)P2V(*e & AMASK) + off;
        if (how) memcpy(p, b, k); else memcpy(b, p, k);
        va += k; b += k; n -= k;
    }
    return 0;
}
int space_read (uint64_t c, uint64_t va, void *d, uint32_t n)       { return walk(c, va, d, n, 0); }
int space_write(uint64_t c, uint64_t va, const void *s, uint32_t n) { return walk(c, va, (void *)s, n, 1); }
int space_poke (uint64_t c, uint64_t va, const void *s, uint32_t n) { return walk(c, va, (void *)s, n, 2); }

static uint32_t count(uint64_t phys, int level) {
    uint32_t n = 0;
    uint64_t *t = P2V(phys);
    for (int i = 0; i < 512; i++)
        if (t[i] & PTE_PRESENT) n += level ? count(t[i] & AMASK, level - 1) : 1;
    return n;
}
uint32_t space_pages(uint64_t cr3) {
    uint32_t n = 0;
    uint64_t *t = P2V(cr3);
    for (int i = 0; i < 256; i++) if (t[i] & PTE_PRESENT) n += count(t[i] & AMASK, 2);
    return n;
}
