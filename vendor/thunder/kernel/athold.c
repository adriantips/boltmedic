// Atheros Wi-Fi cards from before the AR9300 family: AR9280, AR9285 and AR9287, the ones in half the laptops of 2010. No firmware here either.
// Same idea as ath.c, but these write their answers right into the note we handed them, and each one keeps its own data in a way of its own. Learned from Atheros' published code, written by us.
#include "athold.h"
#define AGC 0x9860
#define MORE_EARS 0
#define TICKS (kind == K9287 && rev >= 3 ? 117 : wide ? 88 : 44)
enum { K9280, K9285, K9287 }; static int kind;
#include "athair.h"
static const struct { u16 ver, at, size; u8 least; const char *name; const struct oldtab *t; } kinds[] = { { 0x80, 256, sizeof(struct old80), 1, "AR9280", &old_9280 }, { 0xC0, 64, sizeof(struct old85), 2, "AR9285", &old_9285 }, { 0x180, 128, sizeof(struct old87), 2, "AR9287", &old_9287 } };
static const struct { u16 id; u8 kind; } cards[] = { { 0x29, K9280 }, { 0x2A, K9280 }, { 0x2B, K9285 }, { 0x2D, K9287 }, { 0x2E, K9287 } };
static union { struct oldbase b; struct old80 a; struct old85 e; struct old87 k; u16 w[1628]; } ee; static const struct oldtab *T; static int minor, quick5, open, xe;      // quick5: 5 GHz runs on a faster clock. open: it can't feel how loud it is, only how warm. xe: a later AR9285
static void a32(u32 a, u32 m, int v) { m32(a, m, v); delay_us(100); }

// ---- awake, asleep, and from the beginning
static void ints(int on) {
    if (!on || me.mute) { w32(0x24, 0); r32(0x24); w32(0x403C, 0); w32(0x402C, 0); r32(0x402C); return; } w32(0x24, 1); w32(0x403C, 2); w32(0x4030, 2); w32(0x402C, 0x23F60); w32(0x4034, 0x23F60);
}
static int again(int cold) {
    w32(0x704C, 3); if (r32(0x4028) & 0x3000) { w32(0x402C, 0); w32(0x4000, 0x101); } else w32(0x4000, 1); w32(0x7000, cold ? 3 : 1); delay_us(100); w32(0x7000, 0); if (!bits(0x7000, 3, 0, 100000)) return stuck("starting over"); w32(0x4000, 0); if (cold) w32(0x14, 0); return 0;
}
static int power(void) {
    w32(0x704C, 3); w32(0x4000, 1); w32(0x7040, 0); delay_us(20); w32(0x4000, 0); w32(0x7040, 1); if (!bits(0x7044, 63, 2, 100000)) return stuck("powering up"); if (again(1)) return -EIO;
    u32 v = r32(0x4020); rev = v >> 8 & 15; if ((v & 255) == 255 && (v & 0xFFFC0000) >> 12 == kinds[kind].ver && rev >= kinds[kind].least) return 0; kprintf("[wifi] an Atheros chip we don't know, %08x\n", v); strlcpy(where, "a chip we don't know", 40); return -ENODEV;
}
static void clocks(void) { w32(0x7014, five && !quick5 ? 0x2850 : 0x142C); delay_us(1000); w32(0x7048, 2); }
static int awake(void) {
    if ((r32(0x7044) & 15) == 1) { if (power()) return -EIO; clocks(); } on32(0x704C, 1); delay_us(50); for (int i = 0; (r32(0x7044) & 63) != 2; i++) { if (i > 200 || gone) return stuck("waking up"); nap(1); on32(0x704C, 1); } off32(0x8004, B(18)); return 0;
}
static void sleep(void) { on32(0x8004, B(18)); off32(0x704C, 1); w32(0x4000, 0x101); off32(0x7040, 1); }
static void bus(void) {      // the half of it that talks PCIe wants a few words too. The oldest ones are plain PCI
    if (r32(0x4020) >> 13 & 1) return; load(T->pcie, 1); nap(1); on32(0x4014, B(19)); xe = kind == K9285 && (r32(0x7868) & 7) == 1; w32(0x4004, kind == K9280 ? 0x40073B : kind == K9287 ? 0x4A05CB : 0x4A05CB | 0xC0 | (xe ? B(23) : 0));
}

// ---- what's burned in. Numbers of two and four bytes can be the wrong way around, that depends on who wrote it
static int word(u32 o, u16 *v) { r32(0x2000 + o * 4); if (!bits(0x407C, B(16) | B(18), 0, 2000)) return 0; *v = (u16)r32(0x407C); return 1; }
static void flip2(u16 *p, int n) { for (; n--; p++) *p = (u16)(*p << 8 | *p >> 8); }
static void flip4(void *q_, int n) { u8 *p = q_; for (; n--; p += 4) { u8 t = p[0]; p[0] = p[3]; p[3] = t; t = p[1]; p[1] = p[2]; p[2] = t; } }
#define FLIP(m, n) do { flip4((m)->ant, (n) + 1); for (int i_ = 0; i_ < 5; i_++) { u16 t_ = (m)->spur[i_].at; flip2(&t_, 1); (m)->spur[i_].at = t_; } } while (0)
static int own(void) {
    u16 v = 0, sum = 0; int n = kinds[kind].size / 2; if (!word(0, &v) || v != 0xA55A) return stuck("reading its own data, there is none"); for (int i = 0; i < n; i++) if (!word((u32)(kinds[kind].at + i), &ee.w[i])) return stuck("reading its own data");
    int turned = ee.b.misc & 1; if (turned) { v = ee.w[0]; flip2(&v, 1); } else v = ee.w[0]; for (int i = 0; i < MIN(v / 2, n); i++) sum ^= ee.w[i];
    if (turned) { flip2(ee.w, 3); flip2(ee.w + 4, 2); flip2(ee.w + 10, 3); if (kind == K9280) { FLIP(&ee.a.m[0], 3); FLIP(&ee.a.m[1], 3); } else if (kind == K9285) FLIP(&ee.e.m, 1); else FLIP(&ee.k.m, 2); }
    if (sum != 0xFFFF || ee.b.ver >> 12 != 14) { kprintf("[wifi] what's burned in makes no sense (sum %x, version %x)\n", sum, ee.b.ver); return stuck("reading its own data, it makes no sense"); }
    minor = ee.b.ver & 0xFFF; open = kind == K9280 ? ee.a.open : kind == K9287 ? ee.k.open : 0; if (kind == K9287 && !open) return stuck("an AR9287 with a power meter, we've never heard of one"); quick5 = kind == K9280 && (minor <= 16 || ee.a.fast);
    memcpy(me.mac, ee.b.mac, 6); if (!fine(me.mac)) { krand_bytes(me.mac, 6); me.mac[0] = (me.mac[0] & 0xFC) | 2; } int most = kind == K9285 ? 1 : 3; txc = ee.b.txc & most; rxc = ee.b.rxc & most; if (!txc) txc = kind == K9287 ? 3 : 1; if (!rxc) rxc = most;
    me.two = kind != K9280 || !(ee.b.can & 1); me.streams = txc == 3 && rxc == 3 ? 2 : 1; if ((ee.b.can & 12) == 12 || (me.two && ee.b.can & 8)) me.wide = 0; return 0;
}
// the same things, whichever of the three wrote them down, for the band we're on
static struct { u32 ant[2], com; int gain; u8 turn, turn40, att[2], mar[2], adc, xoff, rxon, xon, loud, gains, over, bias, data, paon, more40, att1[2], mar1[2], att2[2], mar2[2]; s8 iqi[2], iqq[2]; u16 spur[5]; const u8 *pier, *cal, *cck, *leg, *h20, *h40, *ci, *ce; int np, size, all, nt, nc, ne, step; } bd;
#define TAKE(m, n) do { bd.com = (m)->com; bd.gain = 0; for (int i = 0; i < (n); i++) { bd.ant[i] = (m)->ant[i]; bd.gain = MAX(bd.gain, (int)(m)->gain[i]); bd.att[i] = (m)->att[i]; bd.mar[i] = (m)->mar[i]; bd.att1[i] = (m)->att1[i]; bd.mar1[i] = (m)->mar1[i]; bd.iqi[i] = (m)->iqi[i]; bd.iqq[i] = (m)->iqq[i]; } \
    bd.turn = (m)->turn; bd.turn40 = (m)->turn40; bd.adc = (m)->adc; bd.xoff = (m)->xoff; bd.rxon = (m)->rxon; bd.xon = (m)->xon; bd.loud = (m)->loud; bd.gains = (m)->gains; bd.over = (m)->over; bd.bias = (m)->bias; bd.data = (m)->data; bd.paon = (m)->paon; bd.more40 = (m)->more40; for (int i = 0; i < 5; i++) bd.spur[i] = (m)->spur[i].at; } while (0)
#define ROWS(s, p, c, a, b, d) do { bd.pier = (s)->p; bd.np = sizeof (s)->p; bd.cal = (s)->c[0][0]; bd.size = sizeof (s)->c[0][0]; bd.all = sizeof (s)->c[0]; bd.cck = (s)->fcck[0]; bd.leg = (s)->a[0]; bd.h20 = (s)->b[0]; bd.h40 = (s)->d[0]; bd.nt = ARRLEN((s)->a); bd.ci = (s)->ci; bd.nc = sizeof (s)->ci; bd.ne = ARRLEN((s)->ce[0][0]); bd.step = sizeof (s)->ce[0]; bd.ce = (s)->ce[0][txc == 3][0]; } while (0)
static void settings(void) {
    if (kind == K9280) { const struct old80m *m = &ee.a.m[!five]; TAKE(m, 2); for (int i = 0; i < 2; i++) { bd.att2[i] = m->att2[i]; bd.mar2[i] = m->mar2[i]; } if (five) ROWS(&ee.a, pf5, cal5, leg5, h205, h405); else ROWS(&ee.a, pf2, cal2, leg2, h202, h402); }
    else if (kind == K9285) { TAKE(&ee.e.m, 1); bd.att2[0] = ee.e.m.att2[0]; bd.mar2[0] = ee.e.m.mar2[0]; ROWS(&ee.e, pf2, cal2, leg2, h202, h402); } else { TAKE(&ee.k.m, 2); ROWS(&ee.k, pf2, cal2, leg2, h202, h402); }
    if (minor < 2 && kind != K9287) bd.more40 = 2; while (bd.np > 1 && bd.pier[bd.np - 1] == 255) bd.np--;
}

// ---- how this board is wired up
static void board(void) {
    int n = kind == K9285 ? 1 : 2, early = minor < 3 && kind != K9287; w32(0x9964, bd.com);
    for (int i = 0; i < n; i++) {
        u32 a = (u32)i << 12; w32(0x9960 + a, bd.ant[i]); m32(0x9920 + a, 31, bd.iqq[i]); m32(0x9920 + a, 0x7E0, bd.iqi[i]);
        for (u32 c = a; c <= (n == 1 ? 0x1000 : a); c += 0x1000) {
            if (!early) { m32(0xA20C + c, 0x1F000, bd.mar1[i]); m32(0xA20C + c, 63, bd.att1[i]); if (kind != K9287) { m32(0xA20C + c, 0x3E0000, bd.mar2[i]); m32(0xA20C + c, 0xFC0, bd.att2[i]); } } m32(0x9848 + c, 0x3F80, !early ? bd.att[i] : five ? 44 : 23); m32(0x9848 + c, 0x1FC000, bd.mar[i]);
        }
    }
    m32(0x9844, 0x3F80, wide && !early ? bd.turn40 : bd.turn); m32(0x9850, 0xFF, bd.adc); w32(0x9834, (u32)bd.xoff << 24 | (u32)bd.xoff << 16 | (u32)bd.xon << 8 | bd.xon); m32(0x9828, 0xFF0000, bd.rxon); m32(0x9864, 0xFF000, bd.loud); m32(0x99B8, 0xFF, bd.loud); if (minor >= 2 || kind == K9287) { m32(0x9824, 0xFF, bd.data); m32(0x9824, 0xFF00, bd.paon); }
    if (kind == K9280) {
        const struct old80m *m = &ee.a.m[!five]; u32 p = five ? 0x7818 : 0x7810, s = five ? 0x783C : 0x7834, o = five ? 0x70000 : 0x3800000, d = five ? 0x380000 : 0x1C000000; a32(p, o, m->ob); a32(p, d, m->db); a32(s, o, m->ob1); a32(s, d, m->db1); a32(0x7894, 0xC0000000, m->bias); a32(0x7894, B(21), m->flags >> 5 & 1); a32(0xA3D8, 1, m->flags >> 6 & 1);
        if (minor >= 19) m32(0xA204, 12, m->misc); if (minor >= 20) { a32(0x7890, B(18), five && ee.a.hi5 ? 0 : ee.a.lp); m32(0x9944, 0x38, m->misc >> 2); m32(0xA27C, 0x7C00, ee.a.cck); }
    } else if (kind == K9287) {
        const struct old87m *m = &ee.k.m; u32 v = (u32)(m->db1 & 7) << 29 | (u32)(m->db2 & 7) << 26 | (u32)(m->obc & 7) << 23 | (u32)(m->obp & 7) << 20 | (u32)(m->obq & 7) << 17 | (u32)(m->obo & 7) << 14; for (int i = 0; i < 2; i++) { u32 a = i ? 0x785C : 0x7808; w32(a, (r32(a) & 0x3FFF) | v); delay_us(100); } a32(0x78B4, 0xC0000000, m->bias);
    } else {
        const struct old85m *m = &ee.e.m; int o[] = { m->ob01 & 15, m->ob01 >> 4, m->ob23 & 15, m->ob23 >> 4, m->ob4 & 15 }, d[] = { m->db01 & 15, m->db01 >> 4, m->db23 & 15, m->db23 >> 4, m->db4 & 15 }, e[] = { m->dc01 & 15, m->dc01 >> 4, m->dc23 & 15, m->dc23 >> 4, m->dc4 & 15 };
        if (m->ver < 2) for (int i = 1; i < 5; i++) { int k = m->ver ? 1 : 0; o[i] = o[k]; d[i] = d[k]; e[i] = e[k]; } if (!m->ver) for (int i = 0; i < 5; i++) e[i] = d[0];
        u32 v = r32(0x7828) & 0xFF000000, w = r32(0x782C) & 0x7FF; for (int i = 0; i < 5; i++) { v |= (u32)(o[i] & 7) << (21 - 3 * i); if (i < 3) v |= (u32)(d[i] & 7) << (6 - 3 * i); else w |= (u32)(d[i] & 7) << (29 - 3 * (i - 3)); w |= (u32)(e[i] & 7) << (23 - 3 * i); } w32(0x7828, v); delay_us(100); w32(0x782C, w); delay_us(100);
        if (!ee.e.txg && m->scale & 31) { static const struct { u16 a; u32 at; } g[] = { { 0xA278, 0x2108421 }, { 0xA394, 0x2108421 }, { 0xA3DC, 0x2108421 }, { 0xA27C, 0x8021 }, { 0xA398, 0x21 }, { 0xA3E0, 0x21 } }; for (u32 i = 0; i < ARRLEN(g); i++) w32(g[i].a, (r32(g[i].a) & ~(g[i].at * 31)) | g[i].at * (m->scale & 31)); }
        if (m->ver >= 3) {     // two aerials and one radio. Let it pick by itself, if the board says it can
            u32 x = m->ob4 >> 4, y = m->db4 >> 4; int both = (x & 9) == 9; v = (r32(0x99AC) & ~0x7F000000u) | (x & 1) << 24 | (both ? 1 : y & 3) << 25 | (both ? 2 : y >> 2 & 3) << 27 | (x >> 1 & 1) << 29 | (x >> 2 & 1) << 30; if (both) v &= ~0x7E00u; w32(0x99AC, v); m32(0xA208, B(13), (int)(x >> 3 & 1));
        }
    }
}

// ---- how loud. What the board can do, but never more than the strictest country allows
static int goal(const u8 *t, int step, int n, int k, int at) { int x[8], y[8], i = 0; for (; i < n && t[i * step] != 255; i++) { x[i] = mhz(t[i * step]); y[i] = t[i * step + 1 + k]; } return near(at, x, y, i); }
static int allowed(int f, int mode) {
    int m = 63; for (int i = 0; i < bd.nc && bd.ci[i]; i++) if ((bd.ci[i] & 15) == mode) { const u8 *b = bd.ce + i * bd.step; for (int k = 0; k < bd.ne && b[k * 2] != 255; k++) { int at = mhz(b[k * 2]); if (at == f) { m = MIN(m, b[k * 2 + 1] & 63); break; } if (f < at) { if (k && mhz(b[k * 2 - 2]) < f && b[k * 2 - 1] >> 6) m = MIN(m, b[k * 2 - 1] & 63); break; } } } return m;
}
static int offset(void) { return kind == K9280 && minor >= 21 ? ee.a.off : -5; }      // where their table starts, in dBm
static void loudness(void) {
    int f = main20(), c = mid(), e = f + (side == 1 ? -20 : 20), up = -2 * offset(), top = MAX(40 - bd.gain - (txc != 3 ? 0 : kind == K9280 ? ee.a.m[!five].less2 : 6), 0), leg[4], cck[4] = { 0 }, a[8], b[8] = { 0 }, xl = 0, xc = 0, less = kind == K9280 && open ? 2 : 0;
#define LV(v) MAX(MIN((v) + up, 63), 0)
#define EACH(v, n, t, w, rows, at, mode) do { int m_ = MIN(top, MIN(allowed(at, mode), allowed(f, mode))); for (int i = 0; i < (n); i++) v[i] = LV(MIN(m_, goal(t, w, rows, i, at))); } while (0)
#define Q(a, p, q, r, s) w32(a, (u32)(p) | (u32)(q) << 8 | (u32)(r) << 16 | (u32)(s) << 24)
    EACH(leg, 4, bd.leg, 5, bd.nt, f, five ? 0 : 2); if (!five) { EACH(cck, 4, bd.cck, 5, 3, f, 1); for (int i = 0; i < 4; i++) cck[i] = MAX(cck[i] - less, 0); } EACH(a, 8, bd.h20, 9, bd.nt, f, five ? 6 : 5);
    Q(0x9934, leg[0], leg[0], leg[0], leg[0]); Q(0x9938, leg[0], leg[1], leg[2], leg[3]); if (!five) { Q(0xA234, cck[0], leg[0], cck[1], cck[1]); Q(0xA238, cck[2], cck[2], cck[3], cck[3]); } Q(0xA38C, a[0], a[1], a[2], a[3]); Q(0xA390, a[4], a[5], a[6], a[7]);
    if (wide) {
        EACH(b, 8, bd.h40, 9, bd.nt, c, five ? 8 : 7); xl = LV(MIN(MIN(top, allowed(e, five ? 0 : 2)), goal(bd.leg, 5, bd.nt, 0, e))); if (!five) xc = MAX(LV(MIN(MIN(top, allowed(e, 1)), goal(bd.cck, 5, 3, 0, e))) - less, 0); int dup = b[0]; for (int i = 0; i < 8; i++) b[i] = MIN(b[i] + bd.more40, 63);
        Q(0xA3CC, b[0], b[1], b[2], b[3]); Q(0xA3D0, b[4], b[5], b[6], b[7]); Q(0xA3D4, MAX(dup - less, 0), dup, xc, xl);
    }
    if (kind == K9280) w32(0xA3C8, (u32)(ee.a.m[!five].less3 & 63) << 6 | (ee.a.m[!five].less2 & 63)); w32(0x993C, 63);
}

// ---- and what they measured when it left the factory: this much power looks like that on the meter
static u8 gain0[22]; static int pd0, drift;
static int along(const u8 *p, const u8 *v, int x) { int i = 0; while (i < 3 && x > p[i + 1]) i++; return p[i] >= p[i + 1] ? v[i] : ((x - p[i]) * v[i + 1] + (p[i + 1] - x) * v[i]) / (p[i + 1] - p[i]); }
static void curve(const u8 *a, const u8 *b, int la, int lb, int at, int n, int over, int *edge, u8 *o) {
    static u8 t[4][132]; int lo[4], hi[4], k = 0, half = bd.size / 2; for (int i = 0; i < n; i++) {
        const u8 *pa = a + i * 5, *pb = b + i * 5; int j = 0; lo[i] = MAX(pa[0], pb[0]); hi[i] = MAX(lo[i], MIN((int)pa[4], (int)pb[4])); for (; j <= (hi[i] - lo[i]) / 2; j++) { int p = lo[i] + 2 * j, x = along(pa, pa + half, p), y = along(pb, pb + half, p); t[i][j] = (u8)(la == lb ? x : (x * (lb - at) + y * (at - la)) / (lb - la)); }
    }
    for (int i = 0; i < n; i++) {       // stick them together, one for loud, one for quiet, and keep going a bit past both ends
        const u8 *v = t[i]; edge[i] = MIN(i == n - 1 ? hi[i] / 2 : (hi[i] + lo[i + 1]) / 4, 63); int s = i ? edge[i - 1] - lo[i] / 2 - over + 1 : -(lo[0] / 2), size = (hi[i] - lo[i]) / 2 + 1, end = edge[i] + over - lo[i] / 2, m = MIN(end, size), st = size > 1 ? MAX(v[1] - v[0], 1) : 1;
        for (; s < 0 && k < 127; s++) o[k++] = (u8)MAX(v[0] + s * st, 0); for (; s < m && k < 127; s++) o[k++] = v[s]; st = size > 1 ? MAX(v[size - 1] - v[size - 2], 1) : 1; for (; s <= end && k < 127; s++) o[k++] = (u8)MIN(v[size - 1] + (s - m + 1) * st, 255);
    }
    for (int i = n; i < 4; i++) edge[i] = kind == K9285 ? 58 : edge[n - 1]; if (!k) o[k++] = 0; for (; k < 128; k++) o[k] = o[k - 1];
}
static void curves(void) {
    int over = minor >= 2 || kind == K9287 ? bd.over & 15 : (int)(r32(0xA26C) & 15), n = 0, g[4] = { 0 }, at = five ? (mid() - 4800) / 5 : mid() - 2300, l = 0, r = 0; for (int i = 3; i >= 0 && n < (kind == K9285 ? 2 : 4); i--) if (bd.gains >> i & 1) g[n++] = i; n = MAX(n, 1);
    w32(0xA258, (r32(0xA258) & ~0x3FC000u) | (u32)(n - 1) << 14 | (u32)g[0] << 16 | (u32)g[1] << 18 | (u32)g[2] << 20); while (l + 1 < bd.np && bd.pier[l + 1] <= at) l++; r = l + 1 < bd.np && bd.pier[l] < at ? l + 1 : l; pd0 = open && !five ? bd.cal[10] : 0; drift = 0;
    for (int c = 0; c < 2; c++) if (txc >> c & 1) {
        const u8 *a = bd.cal + c * bd.all + l * bd.size, *b = bd.cal + c * bd.all + r * bd.size; u32 to = (u32)c << 12; int edge[4]; u8 o[128]; if (kind == K9287) { int p = l == r ? (s8)a[0] : ((s8)a[0] + (s8)b[0]) / 2; m32(0xA270, 0x3000000, 3); m32(0xB270, 0x3000000, 3); m32(0xA398 + to, 0xFF0000, p); continue; }
        if (open) { int k = 0, p = (l == r ? a[0] : (a[0] + b[0]) / 2) / 2; while (k < 21 && b[20] > gain0[k]) k++; m32(0xA270, 0x3000000, 3); m32(0xB270, 0x3000000, 3); m32(0xA274, 0x1F80000, k); for (int i = 0; i < 128; i++) o[i] = i < p ? 0 : 255; for (int i = 0; i < 4; i++) edge[i] = 56; }
        else curve(a, b, bd.pier[l], bd.pier[r], at, n, over, edge, o);
        if (kind == K9280) { int d = MIN((offset() + 5) * 2, 127); for (int i = 0; i < n && !open; i++) edge[i] = MAX(MIN(edge[i] - d, 63 - over), 0); if (d > 0) for (int i = 0; i < 128; i++) o[i] = o[MIN(i + d, 127)]; }
        w32(0xA26C + to, (u32)(open ? 6 : over) | (u32)edge[0] << 4 | (u32)edge[1] << 10 | (u32)edge[2] << 16 | (u32)edge[3] << 22); for (u32 i = 0; i < 128; i += 4) w32(0xA280 + to + i, o[i] | (u32)o[i + 1] << 8 | (u32)o[i + 2] << 16 | (u32)o[i + 3] << 24);
    }
}
static void warmth(void) {      // no meter, but it gets louder and quieter with the weather, and that we can work out
    int now = r32(0xA264) >> 1 & 255, d; if (!open || !pd0 || !now) return; if (kind == K9287) { int s = minor >= 2 ? ee.k.slope : 0; d = s ? (now - pd0) * 4 / s : 0; m32(0xA398, 0xFC00, d); m32(0xB398, 0xFC00, d); drift = d; return; }
    d = minor >= 20 && ee.a.hi5 ? (now - pd0 + 4) / 8 : (now - pd0 + 5) / 10; if (d == drift) return; drift = d; for (u32 i = 1; i < 22; i++) m32(0xA300 + i * 4, 0x7F000, MAX(gain0[i] - d, 0));
}

// ---- keeping its own crystals out of what it hears
static void whistles(void) {
    int c = mid(), d = 0, reach = wide ? 19 : 10, hit = 0; off32(0xA22C, 0x40); for (int i = 0; i < 5 && !hit; i++) if (bd.spur[i]) { d = bd.spur[i] / 10 + (five ? 4900 : 2300) - c; hit = d < reach && d > -reach; } if (!hit) return;
    int off = !wide ? d : d < 0 ? d + 10 : d - 10, bin = d * 320; u32 near_[4] = { 0 }, m[8] = { 0 }; on32(0x9920, 0xF0000000); w32(0x994C, 0xFFu << 18 | B(17) | 0xFFu << 9 | B(8) | 40); w32(0x99A0, B(30) | ((u32)(off * 2048 / (five ? 40 : 44)) & 0x3FF) << 20 | ((u32)(d * (wide ? 262144 : 524288) / 10) & 0xFFFFF)); w32(0x99C0, (u32)(wide && d < 0) << 28);
    for (int i = -61; i <= 61; i++) {      // the tones right next to it, not to be trusted
        int far = i * 100 - bin, k = i < 0 ? i + 60 : i + 59, n = i < 0 ? -i : i, g = n > 45 ? 3 : n > 30 ? 2 : n > 15 ? 1 : 0; static const u8 lo[] = { 1, 16, 31, 46 }, hi[] = { 15, 30, 45, 61 }; if (far < 0) far = -far; if (!i) continue; if (far < 100 && k >= 0 && k < 120) near_[k / 30] |= B(k % 30); if (far < 75) m[i < 0 ? g : g + 4] |= B((i < 0 ? hi[g] - n : n - lo[g]) * 2);
    }
    static const u16 pa[] = { 0x9980, 0x9984, 0xA3B0, 0xA3B4 }, pb[] = { 0x9998, 0x999C, 0x99D4, 0x99D8 }, ma[] = { 0x990C, 0x9908, 0x9904, 0x9900, 0x9988, 0x998C, 0x9990, 0x9994 }, mb[] = { 0xA3AC, 0xA3A8, 0xA3A4, 0xA3A0, 0xA3B8, 0xA3BC, 0xA3C0, 0xA3C4 }; for (int i = 0; i < 4; i++) { w32(pa[i], near_[i]); w32(pb[i], near_[i]); } for (int i = 0; i < 8; i++) { w32(ma[i], m[i]); w32(mb[i], m[i]); }
}

// ---- it measures itself, and we wait
static int settled(void) { on32(AGC, 1); return bits(AGC, 1, 0, 200000) ? 0 : stuck("measuring itself"); }
static int carrier(void) {
    on32(0xA358, 2); if (!wide) { on32(0xA358, 1); on32(0x9804, 4); off32(AGC, B(16)); off32(0xA258, B(22)); if (settled()) return -EIO; off32(0x9804, 4); off32(0xA358, 3); } off32(0x982C, B(15)); on32(AGC, B(16)); on32(0xA258, B(22)); if (settled()) return -EIO; on32(0x982C, B(15)); off32(0xA358, 2); off32(AGC, B(16)); return 0;
}
static void amplifier(int fresh) {      // only the AR9285: turn the last amplifier's knob one bit at a time until it's in balance. If it never moves, look less often
    static int was = -1, gap = 1, skip; if (kind != K9285 || ee.e.txg == 1) return; if (!fresh && skip) { skip--; return; } static const u16 a[] = { 0x786C, 0x7854, 0x7820, 0x7824, 0x7868, 0x783C, 0x7838 }; u32 old_[7]; for (int i = 0; i < 7; i++) old_[i] = r32(a[i]);
    off32(0x7834, 1); on32(0x9808, B(27)); on32(0x786C, B(23)); on32(0x7854, 0x1A0); off32(0x7824, B(12)); off32(0x7838, 2); off32(0x7820, B(11) | B(23) | B(24) | B(25)); m32(0x783C, 0x1C000, 7); m32(0x7838, 0xE0000000, 0); int cc = r32(0x7834) >> 11 & 15; m32(0x7834, 0x7800, 15); w32(0x7868, 0xCA0358A0); delay_us(30); m32(0x7834, 0x3F00000, 0); off32(0x7828, B(25));
    for (int i = 25; i > 19; i--) { on32(0x7834, B(i)); delay_us(1); m32(0x7834, B(i), (int)(r32(0x7840) & 1)); } on32(0x7828, B(25)); delay_us(1); m32(0x7828, B(25), (int)(r32(0x7840) & 1)); int now = (int)((r32(0x7834) >> 20 & 63) << 1 | (r32(0x7828) >> 25 & 1));
    if (!fresh && now == was) { gap = MIN(gap * 2, 8); skip = gap; } else { gap = 1; skip = 0; was = now; } on32(0x7834, 1); off32(0x9808, B(27)); for (int i = 0; i < 7; i++) w32(a[i], old_[i]); m32(0x7834, 0x7800, cc);
}
static int measure(void) {
    if (kind != K9285) { if (kind == K9280) off32(0x982C, B(15)); on32(AGC, B(16)); if (settled()) return -EIO; if (kind == K9280) on32(0x982C, B(15)); off32(AGC, B(16)); return 0; } if (carrier()) return -EIO;
    int top = MIN((int)(r32(0xA274) >> 13 & 63), 21), n = 0, none = 0; u32 seen = 0; for (int i = 0; i <= top; i++) { u32 b = B(r32(0xA300 + (u32)i * 4) >> 1 & 15); n += !(seen & b); seen |= b; } for (int i = 0; i < n; i++) { u32 v = r32(0xA35C + (u32)i * 4); none += !(v & 0x7FF0000) + !(v & 0xFFD0); }
    if (none > 1) { u32 v = r32(0x7830); w32(0x7830, (v & ~0x700u) | (xe ? 0x500 : 0x400)); int r = carrier(); w32(0x7830, v); if (r) return r; } amplifier(1); return 0;      // too many zeros, so once more with a bit more current
}
// the hearing half gets measured on what's in the air, that takes a while and happens on the side. First how alike its two samplers are, then its two halves
static int phase;
static void begin(void) { for (; phase < 2; phase++) if ((phase || kind != K9287) && (wide || (five && !quick5))) break; if (phase > 2) return; m32(0x9920, 0xF000, phase == 2 || kind == K9280 ? 10 : 2); w32(0x99F0, phase == 2 ? 0 : (u32)phase + 1); on32(0x9920, B(16)); }
static void ears(void) {
    if (phase > 2 || r32(0x9920) & B(16)) return; int per = 32 << (kind == K9280 ? 10 : 2); for (u32 i = 0; i < 2; i++) if (rxc >> i & 1) {
        u32 a = i << 12, m[4]; for (u32 k = 0; k < 4; k++) m[k] = r32(0x9C10 + a + k * 4);
        if (phase == 0) { if (m[0] && m[3]) w32(0x99B4 + a, (r32(0x99B4 + a) & 0xFFFFF000) | ((u32)((u64)m[1] * 32 / m[0]) & 63) << 6 | ((u32)((u64)m[2] * 32 / m[3]) & 63)); }
        else if (phase == 1) w32(0x99B4 + a, (r32(0x99B4 + a) & 0xC0000FFF) | ((u32)((s64)((int)m[1] - (int)m[0]) * 2 / per) & 0x1FF) << 21 | ((u32)((s64)((int)m[2] - (int)m[3]) * 2 / per) & 0x1FF) << 12);
        else { int x = (int)m[2]; u32 ux = x < 0 ? 0u - (u32)x : (u32)x, id = (m[0] / 2 + m[1] / 2) / 128, qd = m[1] / 64; if (!id || !qd) continue; int ic = (int)(ux / id & 63), qc = (int)MIN(m[0] / qd, 200u) - 64; if (x >= 0) ic = 64 - ic; m32(0x9920 + a, 0x7E0, ic); m32(0x9920 + a, 31, MAX(-16, MIN(qc, 15))); }
    }
    if (phase == 2) on32(0x9920, B(11)); else on32(0x99B4, B(30 + phase)); phase++; begin();
}
// ---- how quiet it is when nobody talks. Whatever's louder than that is somebody
static int hush[2][2];
static void quiet(int fresh) {
    int nom = kind == K9285 ? -118 : -112, lo = five ? -122 : -127, hi = kind == K9285 ? -108 : five ? -102 : -97, n = kind == K9285 ? 1 : 2; if (fresh) for (int i = 0; i < 4; i++) hush[i / 2][i % 2] = nom; else { amplifier(0); warmth(); if (r32(AGC) & 2) return; }
    for (int e = 0; e < 1 + wide; e++) for (int i = 0; i < n; i++) { u32 a = (i ? 0xA864u : 0x9864u) + (e ? 0x158 : 0); if (!fresh) { int v = (int)(r32(a) >> (e ? 16 : 20) & 0x1FF); if (v > 255) v -= 512; v = v < lo ? nom : MIN(v, hi); int d = v - hush[e][i]; hush[e][i] += d / 4 ? d / 4 : (d > 0) - (d < 0); } w32(a, (r32(a) & ~0x1FFu) | ((u32)hush[e][i] << 1 & 0x1FF)); }
    off32(AGC, B(15) | B(17)); on32(AGC, 2); bits(AGC, 2, 0, 20000); for (int e = 0; e < 1 + wide; e++) for (int i = 0; i < n; i++) { u32 a = (i ? 0xA864u : 0x9864u) + (e ? 0x158 : 0); w32(a, (r32(a) & ~0x1FFu) | ((u32)-50 << 1 & 0x1FF)); } on32(AGC, B(15)); on32(AGC, B(17)); on32(AGC, 2);
}

// ---- the notes we hand it: 32 numbers each, the first one says where the next one is, and further down it writes how it went
#define ND 128
#define NRX 128
static struct dma_buf rb[NRX], rd; static int rat, rskip; static u8 fresh[5];
static u32 *note(struct dma_buf *d, int i) { return (u32 *)d->virt + i * 32; } static u32 phys(struct dma_buf *d, int i) { return (u32)d->phys + (u32)i * 128; }
static int memory(void) {
    if (rd.virt) return 0; for (int i = 0; i < 5; i++) if (dma_alloc((NF + 1) * 2048, &q[i].b) || dma_alloc(ND * 128, &q[i].d)) return -ENOMEM; for (int i = 0; i < NRX; i++) if (dma_alloc(4096, &rb[i])) return -ENOMEM; if (dma_alloc(NRX * 128, &rd)) return -ENOMEM;
    if ((rd.phys | rb[NRX - 1].phys | q[4].b.phys) >> 32) { kprintf("[wifi] the memory we got is out of the card's reach\n"); return -ENOMEM; } return 0;
}
static void rx_put(int i, int tied) { u32 *w = note(&rd, i); memset(w, 0, 128); w[1] = (u32)rb[i].phys; w[3] = 4032; __asm__ volatile("" ::: "memory"); if (tied) *(volatile u32 *)note(&rd, (i + NRX - 1) % NRX) = phys(&rd, i); }
static void rx_go(void) { for (int i = 0; i < NRX; i++) rx_put((rat + i) % NRX, i); rskip = 0; w32(0x0C, phys(&rd, rat)); w32(8, 4); off32(0x8048, B(5) | B(25)); }
static void rx_on(void) { rat = 0; rx_go(); }

// ---- the whole radio, from nothing to listening on a channel
static void synth(void) {
    u32 f = (u32)mid(), v = r32(0x9874) & 0xC0000000; if (!five) { if (kind == K9287) load(ch == 14 ? T->jp : T->cck, 1); m32(0xA204, 16, ch == 14); w32(0x9874, v | B(29) | B(28) | f * 0x10000 / 15); return; }
    u32 k = minor >= 22 && ee.a.frac & 1 ? 0 : f % 20 == 0 ? 3 : f % 10 == 0 ? 2 : 0; if (k) { u32 n = f * (24 >> k) / 60; w32(0x9874, v | k << 26 | (n & 0x1FF) << 17 | (n & ~0x1FFu) * 2); return; } a32(0x7868, 0xF8000000, 1); w32(0x9874, v | B(28) | f * 0x8000 / 15);
}
static int radio(void) {
    int col = five ? wide ? 2 : 1 : wide ? 3 : 4, rxg = 0, txg = 0; u32 v, ant; settings(); if (awake()) return -EIO; ant = r32(0x8058); w32(0x981C, 0); if ((kind == K9280 && open ? power() : again(0)) || awake()) return -EIO; clocks(); w32(0xA200, !five ? 4 : quick5 ? 0x104 : 0); on32(0x4054, B(17));
    if (kind == K9280) { rxg = minor >= 17 ? MIN(ee.a.rxg, 2) : 2; txg = minor >= 19 && ee.a.txg == 1; } else if (kind == K9285) txg = (ee.e.txg == 1) + (xe ? 2 : 0); w32(0x9800, 7); w32(0x9830, 0); load(T->modes, col); if (kind == K9280 && minor >= 10 && !ee.a.clk) a32(0x7894, B(22), 0); load(T->rx[rxg], col); load(T->tx[txg], col); load(T->common, 1); if (five && quick5) load(T->fast, col);
    int later = kind == K9287 && rev >= 3; if (later) { on32(0x8358, B(10)); on32(0xA200, 0x80); off32(0x8358, B(31)); on32(0x8358, B(31)); } on32(0x8048, B(5) | B(25)); off32(0x8344, 0x100040 | (kind == K9287 ? 0x2000000 : 0)); if (kind != K9280) w32(0xA22C, 0x11);
    v = 0x3C0 | (kind == K9280 ? 0 : r32(0x9804) & 0x800) | (wide ? 4 : 0) | (wide && side == 2 ? 16 : 0); w32(0x9804, v); w32(0x8318, (u32)(wide ? 1 : 0)); w32(0x64, 25 << 16); on32(0x68, 8); w32(0x6C, 15 << 16); w32(0x99A4, (u32)rxc); w32(0xA39C, (u32)rxc); w32(0x832C, (u32)txc);
    if (open) { for (u32 i = 0; i < 22; i++) gain0[i] = (u8)(r32(0xA300 + i * 4) >> 12 & 127); if (kind == K9287) { on32(0xA27C, B(31)); a32(0x7898, 0xC000, 2); } } loudness(); curves(); slope(0x9814, 0x99D0); whistles(); board(); if (gone) return -EIO;
    ourselves(); w32(0x8058, ant || kind == K9285 ? ant : 1); name(home ? who.aid : 0); w32(0x80, ~0u); w32(0x8018, 0x781); synth(); turns(); if (r32(0x4028)) w32(0x4028, ~0u);
    if (later) { w32(0x1030, 0x3AB); w32(0x1070, 0x420); w32(0x10B0, 0xA5EB); w32(0x8014, 0x16001D56); w32(0x801C, 0x12E00074); on32(0x8264, B(29)); m32(0x4024, 0xC0, 3); on32(0x8344, B(17)); } if (slowslot && !five) { u32 us = TICKS; w32(0x1070, 20 * us); w32(0x8014, r32(0x8014) + 11 * us * 0x10001); }
    w32(0xA0, 0x800000 | 0x80000000 | 0x1000000 | 0x40 | 0x100 | 0x800 | 4 | 0x20 | 0x10); w32(0x8118, 0x100AA); w32(0x811C, 0x3210); w32(0x8108, 2 | 5 << 4); w32(0x81EC, 255); for (u32 i = 0; i < 4; i++) w32(0x81F0 + i * 4, ~0u); on32(0x8004, B(29));
    deep = kind == K9285 ? 31 : 63; on32(0x4024, 4); m32(0x30, 7, 5); m32(0x30, 0x3F0, kind == K9285 ? 4 : 8); m32(0x34, 7, 5); w32(0x8114, 0x200); w32(0x8340, kind == K9285 ? 0x380 : 0x700); w32(0x4080, 8); w32(0x28, 0); w32(0x2C, 250 | 700 << 16); memset(fresh, 1, sizeof fresh);
    v = r32(0x9914) & 0x3FFF; w32(0x981C, 1); delay_us((int)(v / 10) + 100); w32(0x80E8, 0x3F3F3F); if (measure()) return -EIO; phase = 0; begin(); quiet(1); return gone ? -EIO : 0;
}
static void deaf(void) {      // stop listening, and drop what it was about to say
    live = 0; ints(0); on32(0x8048, B(5) | B(25)); w32(8, 0x20); bits(8, 4, 0, 10000); if (!busy()) return; w32(0x880, 0x3FF); for (int i = 0; i < 40 && busy() && !gone; i++) delay_us(100); if (busy() && !gone) {
        w32(0x8100, 10 << 16); w32(0x8238, 100); w32(0x8218, r32(0x804C) >> 10); on32(0x8240, 0x40); on32(0x8048, B(22)); delay_us(200); off32(0x8240, 0x40); for (int i = 0; i < 40 && busy() && !gone; i++) delay_us(100); off32(0x8048, B(22)); } w32(0x880, 0);
}

// ---- sending
static void ship(int k, struct job *j) {
    struct lane *l = &q[k]; struct shot o = plan(l, j); int first = l->at; u32 q_ = o.rts ? 0x80008000 : 0;
    for (int i = 0; i < j->n; i++) {
        u32 x = j->i[i], *w = note(&l->d, l->at); struct fr *f = &l->f[x]; u8 *p = ready(l, x); int fl = f->n + 4, last = i + 1 == j->n, next = (l->at + 1) % ND; memset(w, 0, 128); w[0] = last ? 0 : phys(&l->d, next); w[1] = (u32)l->b.phys + (u32)(p - (u8 *)l->b.virt);
        w[2] = (u32)fl | (i ? 0 : 63u << 16 | B(24) | (o.rts ? B(22) : 0)) | (last ? B(29) : 0); w[3] = (u32)(f->n + (f->h & 2)) | (o.multi ? B(24) : 0) | (j->agg ? B(30) | (last ? 0 : B(29)) : 0); if (!i || last) { w[4] = B(15) | (u32)j->t[0] << 16 | (u32)j->t[1] << 20 | (u32)j->t[2] << 24 | (u32)j->t[3] << 28; for (int m = 0; m < 4; m++) w[5] |= code(j->r[m]) << m * 8; }
        if (!i) { w[6] = o.dur[0] | o.dur[1] << 16 | q_; w[7] = o.dur[2] | o.dur[3] << 16 | q_; w[9] = o.pr | o.rr << 20; w[11] = w[12] = w[13] = kind == K9285 ? 0 : 63u << 24; } if (j->agg) w[8] = (i ? 0 : j->bytes) | (last ? 0 : (u32)breath(fl, j->r[0]) << 18); j->last = (u8)l->at; l->at = next;
    }
    j->at = now_ns(); __asm__ volatile("" ::: "memory"); if (fresh[k]) { fresh[k] = 0; w32(0x800 + (u32)k * 4, phys(&l->d, first)); } else *(volatile u32 *)note(&l->d, (first + ND - 1) % ND) = phys(&l->d, first); __asm__ volatile("" ::: "memory"); w32(0x840, B(k)); nsent += j->n; if (j->agg) { nbunch++; nbunched += j->n; }
}
static int landed(int k) {
    struct lane *l = &q[k]; if (!l->nj) return 0; volatile u32 *s = note(&l->d, l->j[0].last) + 14; u32 s9 = s[9]; if (!(s9 & 1)) return 0; __asm__ volatile("" ::: "memory"); u32 s0 = s[0], s1 = s[1], map[2] = { s[3], s[4] }; if (s1 & B(18)) kprintf("[wifi] the card didn't understand what to send\n");
    settle(k, s1 & 1, s0 >> 30 & 1, (s1 & (B(2) | B(16) | B(17))) != 0, (s1 & (B(2) | B(3))) != 0, s9 >> 1 & 0xFFF, map, s9 >> 21 & 3, s1 >> 8 & 15); return 1;
}

// ---- hearing, and everything else it has to say
static int heard(int patience) {
    int n = 0; for (; n < patience && live; n++) {
        volatile u32 *s = note(&rd, rat) + 4; u32 s8_ = s[8]; if (!(s8_ & 1)) break; __asm__ volatile("" ::: "memory"); u32 len = s[1] & 0xFFF, more = s[1] >> 12 & 1; u8 *f = rb[rat].virt; int rs = (signed char)(s[4] >> 24), r = uncode((int)(s[0] >> 24));
        if (rskip || more) { rskip = (int)more; nodd++; } else if (!(s8_ & 2)) nbent++; else if (len >= 14 && len <= 4032) { len -= 4; if ((f[0] & 0x0C) == 8) { u32 h = (u32)hlen(f); if (h & 2 && len > h + 2) { memmove(f + 2, f, h); f += 2; len -= 2; } } nheard++; wl_rx(f, len, rs == -128 || rs > 90 ? 1 : MAX(rs, 0) - 95, r); }
        if (!live) return n; rx_put(rat, 1); rat = (rat + 1) % NRX;
    } if (n) w32(8, 4); return n;
}
static void irq(struct registers *r) { (void)r; irqs++; g_wlirq++; if (live) w32(0x24, 0); }
static void poll(void) {
    if (!live) return; u32 sy = r32(0x4028), is = r32(0x80); if (gone) return; if (is) { w32(0x84, r32(0x84)); w32(0x88, r32(0x88)); w32(0x8C, r32(0x8C)); w32(0x98, r32(0x98)); w32(0x80, is); r32(0x80); }
    if (sy) { w32(0x4028, sy); r32(0x4028); if (sy & 0x1060) { stuck("the card lost its grip on memory"); me.bad = 1; return; } } for (int turn = 0; turn < 4 && live; turn++) { int some = heard(64); for (int k = 0; k < 5 && live; k++) while (live && landed(k)) some++; if (!some) break; }
    if (live && is & 0x10) { w32(8, 0x20); bits(8, 4, 0, 10000); while (live && heard(64)) w32(8, 0x20); if (live) { bits(8, 4, 0, 10000); rx_go(); } }      // it ran out of notes and stopped listening
    if (live) ints(1);
}

// ---- up and down
static int start(void) {
    where[0] = 0; me.bad = 0; gone = ones = 0; live = looking = home = 0; int r = memory(); if (r) return r; u64 t = now_ns(); pci_write16(&pd, 4, pci_read16(&pd, 4) | 6); lanes_off(1); if (r32(0x4020) == ~0u && r32(0x7044) == ~0u) { gone = 1; return stuck("saying hello, the card isn't there"); }
    if ((r = power())) return r; clocks(); bus(); static int known; if (!known) { if ((r = own())) return r; known = 1; kprintf("[wifi] %s rev %d, settings from its EEPROM (version 14.%d), antennas %d out %d in, %s\n", kinds[kind].name, rev, minor, __builtin_popcount((u32)txc), __builtin_popcount((u32)rxc), me.two ? "2.4 GHz only" : "2.4 and 5 GHz"); }
    if (chan(1, 0, 0, 1)) { stop(); return -EIO; } kprintf("[wifi] up in %lu ms\n", (now_ns() - t) / 1000000); return 0;
}
static int tell(char *b, int n) { return report(b, n, kinds[kind].name, "its EEPROM", phase, drift, hush[0][0]); }
static struct wl me = { .chip = chip, .wide = 1, .small = 1, .streams = 1, .start = start, .stop = stop, .chan = chan, .tune = tune, .scan = scan, .aim = aim, .join = join, .tick = tick, .slot = slot, .send = send, .poll = poll, .tell = tell, .rate = rate };
struct wl *athold_find(void) {
    static struct pci_dev all[64]; int n = pci_list(all, 64), k = -1; struct pci_bar b; for (int i = 0; i < n && k < 0; i++) if (all[i].vendor == 0x168C) for (u32 c = 0; c < ARRLEN(cards); c++) if (cards[c].id == all[i].device) { kind = cards[c].kind; pd = all[i]; k = i; break; } if (k < 0 || !reach(&b)) return 0;
    T = kinds[kind].t; snprintf(chip, 40, "Atheros %s", kinds[kind].name); kprintf("[wifi] %s (%04x), sold as %04x:%04x, window %lu KB\n", chip, pd.device, pci_read16(&pd, 0x2C), pci_read16(&pd, 0x2E), b.size >> 10);
    msi_install(MSI_VECTOR_BASE + 10, irq); if (pci_msi_enable(&pd, MSI_VECTOR_BASE + 10)) { me.mute = 1; kprintf("[wifi] no interrupts for it, looking by hand\n"); } return &me;
}
