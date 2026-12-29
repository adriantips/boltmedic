// Wi-Fi cards forget everything when the power goes, their own program included. All of those travel in one packed file.
#include "k.h"

extern const u8 fw_pack[], fw_pack_end[];
struct head { char magic[4]; u32 n; struct { char name[48]; u32 size; } f[]; } __attribute__((packed));
static u8 *plain;

// ---- LZMA, the way its specification tells it
struct rc { const u8 *p, *e; u32 range, code; };
struct lens { u16 choice, choice2, low[16][8], mid[16][8], high[256]; };
struct probs { u16 match[12][16], rep[12], g0[12], g1[12], g2[12], longrep[12][16], slot[4][64], spec[115], align[16]; struct lens len, rlen; u16 lit[0x300 << 4]; };

static int bit(struct rc *r, u16 *p) {
    if (r->range < 1u << 24) { r->range <<= 8; r->code = r->code << 8 | (r->p < r->e ? *r->p++ : 0); }
    u32 b = (r->range >> 11) * *p;
    if (r->code < b) { r->range = b; *p = (u16)(*p + ((2048 - *p) >> 5)); return 0; }
    r->range -= b; r->code -= b; *p = (u16)(*p - (*p >> 5)); return 1;
}
static u32 tree(struct rc *r, u16 *p, int n) { u32 m = 1; for (int i = 0; i < n; i++) m = m << 1 | (u32)bit(r, &p[m]); return m - (1u << n); }
static u32 back(struct rc *r, u16 *p, int n) { u32 m = 1, v = 0; for (int i = 0; i < n; i++) { u32 b = (u32)bit(r, &p[m]); m = m << 1 | b; v |= b << i; } return v; }
static u32 length(struct rc *r, struct lens *l, u32 ps) {
    if (!bit(r, &l->choice)) return tree(r, l->low[ps], 3);
    if (!bit(r, &l->choice2)) return 8 + tree(r, l->mid[ps], 3);
    return 16 + tree(r, l->high, 8);
}
static int unlzma(const u8 *in, const u8 *end, u8 *out, u32 n) {
    int d = in[0], lc = d % 9, lp = d / 9 % 5, pb = d / 45;
    if (end - in < 18 || lc + lp > 4 || pb > 4) return -1;
    struct probs *P = kmalloc(sizeof *P); if (!P) return -1;
    for (u32 i = 0; i < sizeof *P / 2; i++) ((u16 *)P)[i] = 1024;
    struct rc r = { in + 18, end, ~0u, (u32)in[14] << 24 | (u32)in[15] << 16 | (u32)in[16] << 8 | in[17] };
    u32 at = 0, r0 = 0, r1 = 0, r2 = 0, r3 = 0, st = 0, nap = 0; int bad = 0;
    while (at < n && !bad) {
        if (at - nap > 65536) { nap = at; if (cur) sleep_for(0); }       // others want to live too
        u32 ps = at & ((1u << pb) - 1);
        if (!bit(&r, &P->match[st][ps])) {
            u32 prev = at ? out[at - 1] : 0, s = 1; u16 *p = P->lit + 0x300 * (((at & ((1u << lp) - 1)) << lc) + (prev >> (8 - lc)));
            if (st >= 7) for (u32 m = out[at - r0 - 1]; s < 256; ) { u32 b = m >> 7 & 1, v; m <<= 1; v = (u32)bit(&r, &p[(1 + b) << 8 | s]); s = s << 1 | v; if (v != b) break; }
            while (s < 256) s = s << 1 | (u32)bit(&r, &p[s]);
            out[at++] = (u8)s; st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6; continue;
        }
        u32 l;
        if (bit(&r, &P->rep[st])) {
            if (!at) { bad = 1; break; }
            if (!bit(&r, &P->g0[st])) { if (!bit(&r, &P->longrep[st][ps])) { if (r0 >= at) { bad = 1; break; } out[at] = out[at - r0 - 1]; at++; st = st < 7 ? 9 : 11; continue; } }
            else { u32 x; if (!bit(&r, &P->g1[st])) x = r1; else { if (!bit(&r, &P->g2[st])) x = r2; else { x = r3; r3 = r2; } r2 = r1; } r1 = r0; r0 = x; }
            l = length(&r, &P->rlen, ps); st = st < 7 ? 8 : 11;
        } else {
            r3 = r2; r2 = r1; r1 = r0; l = length(&r, &P->len, ps); st = st < 7 ? 7 : 10;
            u32 s = tree(&r, P->slot[MIN(l, 3u)], 6); r0 = s;
            if (s > 3) {
                int k = (int)(s >> 1) - 1; r0 = (2 | (s & 1)) << k;
                if (s < 14) r0 += back(&r, P->spec + r0 - s, k);
                else {
                    u32 v = 0; for (int i = k - 4; i; i--) { if (r.range < 1u << 24) { r.range <<= 8; r.code = r.code << 8 | (r.p < r.e ? *r.p++ : 0); } r.range >>= 1; u32 b = r.code >= r.range; if (b) r.code -= r.range; v = v << 1 | b; }
                    r0 += (v << 4) + back(&r, P->align, 4);
                }
            }
        }
        l += 2; if (r0 >= at || l > n - at) { bad = 1; break; }
        while (l--) { out[at] = out[at - r0 - 1]; at++; }
    }
    kfree(P); return bad ? -1 : 0;
}

// ---- and the files in it
struct file *file_open(void *dir, const char *path, u32 fl, u32 mode) {
    (void)dir; (void)fl; (void)mode;
    const struct head *h = (const void *)fw_pack; const char *n = path; for (const char *p = path; *p; p++) if (*p == '/') n = p + 1;
    u32 at = 0, i = 0, all = 0; for (u32 k = 0; k < h->n; k++) all += h->f[k].size;
    for (; i < h->n && strcmp(h->f[i].name, n); i++) at += h->f[i].size;
    if (i == h->n) return ERR_PTR(-ENOENT);
    if (!plain) {
        u64 t = now_ns(); u8 *b = kmalloc(all);
        if (!b || unlzma((const u8 *)&h->f[h->n], fw_pack_end, b, all)) { kfree(b); kprintf("[fw] it won't unpack\n"); return ERR_PTR(-EIO); }
        plain = b; kprintf("[fw] %u KB unpacked in %lu ms\n", all >> 10, (now_ns() - t) / 1000000);
    }
    struct file *f = kmalloc(sizeof *f); if (!f) return ERR_PTR(-ENOMEM);
    f->b = plain + at; f->n = h->f[i].size; return f;
}
long file_kread(struct file *f, u64 off, void *b, u64 n) { if (off >= (u64)f->n) return 0; n = MIN(n, (u64)f->n - off); memcpy(b, f->b + off, n); return (long)n; }
void file_put(struct file *f) { kfree(f); }
