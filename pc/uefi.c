// Modern PCs start this: BOOTX64.EFI, with the whole kernel inside. It finds the screen and the memory, and then it's gone.
#include <stdint.h>
typedef uint64_t N, S; typedef uint16_t C16; typedef void *H;
#define API __attribute__((ms_abi))
typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } guid;
typedef struct { uint32_t version, w, h, format, mask[4], line; } mode_t;
typedef struct gop {
    S (API *query)(struct gop *, uint32_t, N *, mode_t **); S (API *set)(struct gop *, uint32_t); void *blt;
    struct { uint32_t max, now; mode_t *info; N size; uint64_t fb; N fbsize; } *mode;
} gop_t;
typedef struct text { void *reset; S (API *print)(struct text *, C16 *); } text_t;
typedef struct { uint32_t type, pad; uint64_t at, virt, pages, attr; } mem_t;
typedef struct {
    char hdr[24]; void *tpl[2];
    S (API *pages)(int, int, N, uint64_t *); void *free;
    S (API *map)(N *, void *, N *, N *, uint32_t *); void *pool[2], *event[6], *proto[3];
    S (API *handle)(H, const guid *, void **); void *more[9];
    S (API *leave)(H, N); void *count; S (API *stall)(N); S (API *dog)(N, uint64_t, N, C16 *);
    void *conn[2], *open[3], *per; S (API *handles)(int, const guid *, void *, N *, H **); S (API *locate)(const guid *, void *, void **);
} bs_t;
typedef struct { char hdr[24]; C16 *vendor; uint32_t rev; H h0; void *in; H h1; text_t *out; H h2; void *err, *rt; bs_t *bs; } sys_t;
_Static_assert(__builtin_offsetof(bs_t, leave) == 232 && __builtin_offsetof(bs_t, stall) == 248 && __builtin_offsetof(bs_t, handles) == 312 && __builtin_offsetof(bs_t, locate) == 320, "UEFI's table looks different");

struct bootinfo { uint64_t fb; uint32_t w, h, pitch, bpp, n, map, flags, drive; } __attribute__((packed));     // what boltkernel wants to know
struct e820 { uint64_t base, len; uint32_t type, acpi; } __attribute__((packed));
struct extra { char magic[8]; uint64_t tsc_hz; };
#define KERNEL 0x100000ull

extern const uint8_t kernel[], kernel_end[];
__asm__(".section .rdata,\"dr\"\n.globl kernel, kernel_end\n.balign 512\nkernel: .incbin \"" KERNEL_BIN "\"\nkernel_end: .byte 0\n.text\n");

static bs_t *bs; static text_t *out; static uint8_t map[262144];
void *memset(void *p, int c, N n) { uint8_t *b = p; while (n--) *b++ = (uint8_t)c; return p; }
void *memcpy(void *d, const void *s, N n) { uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; return d; }
static uint64_t tsc(void) { uint32_t a, d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return (uint64_t)d << 32 | a; }
static void sorry(C16 *why) { out->print(out, u"\r\n  BoltMedic can't start: "); out->print(out, why); out->print(out, u"\r\n"); bs->dog(0, 0, 0, 0); for (;;) bs->stall(1000000); }
static uint64_t pages(int type, N n) { uint64_t a = 0xFFFFFFFF; if (bs->pages(1, type, n, &a)) sorry(u"not enough memory"); memset((void *)a, 0, n * 4096); return a; }

// 128 columns and 48 lines need 1024 x 768. The best picture is the one they fill
static uint32_t fill(uint32_t w, uint32_t h) { uint32_t s = w / 1024 < h / 768 ? w / 1024 : h / 768; return s ? (uint32_t)(1024ull * s * 768 * s * 1000 / ((uint64_t)w * h)) * 16 + (s > 15 ? 15 : s) : 1; }
static gop_t *screen(void) {
    static const guid G = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } }, E = { 0xbd8c1056, 0x9f36, 0x44ec, { 0x92, 0xa8, 0xa6, 0x33, 0x7f, 0x81, 0x79, 0x86 } };
    gop_t *g = 0, *got = 0; N n = 0, z; H *h = 0; struct { uint32_t n; void *d; } *e;
    if (bs->handles(2, &G, 0, &n, &h)) n = 0;
    for (int must = 1; must >= 0 && !got; must--) for (N i = 0; i < n && !got; i++) {     // one that has a monitor, if anybody knows
        e = 0; if (bs->handle(h[i], &G, (void **)&g) || !g || !g->mode || !g->mode->info) continue;
        if (!must || (!bs->handle(h[i], &E, (void **)&e) && e && e->n)) got = g;
    }
    if (!got && (bs->locate(&G, 0, (void **)&got) || !got)) sorry(u"there's no screen it can draw on");
    uint32_t was = got->mode->now, best = was, top = got->mode->info->format < 2 ? fill(got->mode->info->w, got->mode->info->h) : 0;
    for (uint32_t m = 0; m < got->mode->max; m++) { mode_t *q = 0; if (got->query(got, m, &z, &q) || !q || q->format > 1) continue; uint32_t v = fill(q->w, q->h); if (v > top) { top = v; best = m; } }
    if (best != was && got->set(got, best)) got->set(got, was);
    if (got->mode->info->format > 1) sorry(u"the screen has no plain memory to draw in");
    return got;
}

S API efi_main(H me, sys_t *st) {
    bs = st->bs; out = st->out; bs->dog(0, 0, 0, 0);
    gop_t *g = screen(); mode_t *m = g->mode->info; N size = (N)(kernel_end - kernel);
    uint64_t t = tsc(); bs->stall(50000); t = (tsc() - t) * 20;
    uint64_t at = pages(2, 4); struct bootinfo *bi = (void *)at; struct extra *x = (void *)(at + 512); struct e820 *e = (void *)(at + 4096);
    memcpy(x->magic, "BOLTMEDX", 8); x->tsc_hz = t;
    *bi = (struct bootinfo){ g->mode->fb, m->w, m->h, m->line * 4, 32, 0, (uint32_t)(uint64_t)e, 8, (uint32_t)(uint64_t)x };
    uint64_t k = pages(4, (size + 4095) / 4096); memcpy((void *)k, kernel, size);

    // The first 4 GB three times: where they are, where boltkernel looks for memory, and where it lives itself
    uint64_t p = pages(2, 8), sp, *p4 = (void *)p, *lo = p4 + 512, *hi = p4 + 1024, *kn = p4 + 1536, *d = p4 + 2048;
    p4[0] = (uint64_t)lo | 3; p4[256] = (uint64_t)hi | 3; p4[511] = (uint64_t)kn | 3;
    for (uint64_t i = 0; i < 4; i++) lo[i] = hi[i] = ((uint64_t)d + i * 4096) | 3;
    for (uint64_t i = 0; i < 2048; i++) d[i] = i << 21 | 0x83;
    kn[510] = (uint64_t)d | 3;
    __asm__ volatile("mov %%rsp, %0" : "=r"(sp));
    uint64_t far[] = { g->mode->fb, g->mode->fb + g->mode->fbsize - 1, (uint64_t)efi_main, (uint64_t)map, sp };         // and whatever else we touch up there
    for (int i = 0; i < 5; i++) {
        uint64_t gb = far[i] >> 30; if (gb < 4 || gb > 511 || lo[gb]) continue;
        uint64_t *q = (void *)pages(2, 1); for (uint64_t j = 0; j < 512; j++) q[j] = gb << 30 | j << 21 | 0x83;
        lo[gb] = hi[gb] = (uint64_t)q | 3;
    }
    for (int go = 0; ; go++) {
        N sz = sizeof map, key = 0, ds = 0; uint32_t v = 0, n = 0; if (go == 8) sorry(u"the firmware won't let go");
        if (bs->map(&sz, map, &key, &ds, &v) || bs->leave(me, key)) continue;
        for (N o = 0; o + ds <= sz; o += ds) {          // what the firmware used for starting up is free now. Some hand over hundreds of crumbs
            mem_t *a = (void *)(map + o); uint32_t ty = a->type == 7 || a->type == 3 || a->type == 4 ? 1 : 2;
            if (n && e[n - 1].type == ty && e[n - 1].base + e[n - 1].len == a->at) { e[n - 1].len += a->pages * 4096; continue; }
            if (n < 500 && ty == 1) e[n++] = (struct e820){ a->at, a->pages * 4096, ty, 1 };
        }
        bi->n = n > 256 ? 256 : n; break;
    }
    __asm__ volatile("cli; mov %0, %%cr3; cld; rep movsb; mov %3, %%rdi; jmp *%4" :: "r"(p), "S"(k), "D"(KERNEL), "b"(at), "a"(KERNEL), "c"(size) : "memory");
    __builtin_unreachable();
}
