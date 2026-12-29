// Surgery. The ward links a fix against the running program's own addresses;
// here it gets its pages, and the old functions get a jump on their doorstep.
#include "medic.h"
#include "string.h"

#define LO 0x10000000ull
#define HI 0x18000000ull

static uint32_t u32(const uint8_t *b) { uint32_t v; memcpy(&v, b, 4); return v; }
static uint64_t u64(const uint8_t *b) { uint64_t v; memcpy(&v, b, 8); return v; }

int patch_parse(patch_t *p, const uint8_t *b, uint32_t n) {
    if (n < 28 || memcmp(b, "RX01", 4)) return -1;
    p->base = u64(b + 4);
    p->code_len = u32(b + 12); p->data_off = u32(b + 16);
    p->data_len = u32(b + 20); p->nfun = u32(b + 24);
    if (p->nfun < 1 || p->nfun > PATCH_FUNCS || n < 28 + p->nfun * 16) return -1;
    b += 28; n -= 28;
    for (uint32_t i = 0; i < p->nfun; i++, b += 16, n -= 16) {
        p->fun[i].from = u64(b); p->fun[i].to = u64(b + 8);
        if (p->fun[i].to < p->base || p->fun[i].to >= p->base + p->code_len) return -1;
    }
    uint64_t whole = p->data_len ? (uint64_t)p->data_off + p->data_len : p->code_len;
    if ((p->base & 4095) || p->base < LO || p->base + PATCH_MAX > HI || !p->code_len ||
        whole > PATCH_MAX || whole != n ||
        (p->data_len && ((p->data_off & 4095) || p->data_off < p->code_len))) return -1;
    memcpy(p->bytes, b, n);
    return 0;
}

int patch_apply(life_t *l, const patch_t *p) {
    uint8_t probe;
    for (uint32_t o = 0; o < p->code_len; o += 4096) {
        if (space_read(l->cr3, p->base + o, &probe, 1) == 0) return -1;     // taken
        if (space_map(l->cr3, p->base + o, 0, 1) != 0) return -1;
    }
    for (uint32_t o = 0; o < p->data_len; o += 4096)
        if (space_map(l->cr3, p->base + p->data_off + o, 1, 0) != 0) return -1;
    if (space_poke(l->cr3, p->base, p->bytes, p->code_len) != 0) return -1;
    if (p->data_len && space_poke(l->cr3, p->base + p->data_off, p->bytes + p->data_off, p->data_len) != 0) return -1;
    for (uint32_t i = 0; i < p->nfun; i++) {
        uint8_t jmp[5] = { 0xE9 };
        int32_t rel = (int32_t)(p->fun[i].to - (p->fun[i].from + 5));
        memcpy(jmp + 1, &rel, 4);
        if (space_poke(l->cr3, p->fun[i].from, jmp, 5) != 0) return -1;
    }
    return 0;
}
