// Atheros Wi-Fi cards of the AR9300 family: AR9485, AR9462, AR9565, AR9380, AR9580. They have no firmware at all, the card does what it's told and nothing else.
// So waking up the radio, measuring how crooked it is, picking speeds and packing bundles all happens here. Learned from Qualcomm Atheros' own published code, written by us.
#include "ath.h"
#define AGC 0xA2C4
#define MORE_EARS (bt ? B(19) : 0)
#define TICKS (wide ? 88 : 44)
static int bt;
#include "athair.h"
enum { K9485, K9462, K9565, K9380, K9580 };
static const struct { u16 id, ver; u8 kind; const char *name; } cards[] = { { 0x32, 0x240, K9485, "AR9485" }, { 0x34, 0x280, K9462, "AR9462" }, { 0x36, 0x2C0, K9565, "AR9565" }, { 0x30, 0x1C0, K9380, "AR9380" }, { 0x33, 0x1C0, K9580, "AR9580" } };
static const struct athtab *T; static struct athee ee;
static int kind, big, small1, ncal; static u32 msi;    // big: AR9380 and AR9580, three radios in one

// ---- awake, asleep, and from the beginning
static void ints(int on) {
    u32 sy = kind == K9485 ? 0x23F20 : 0x23F60; if (!on || me.mute) { w32(0x40D4, 0); w32(0x24, 0); w32(0x402C, 0); w32(0x403C, 0); r32(0x24); return; }
    w32(0x24, 1); w32(0x403C, 2); w32(0x4030, 2); w32(0x40D4, 7); w32(0x40C8, 7); w32(0x40A4, (msi | 1) & (kind == K9485 ? 0xFFA0C9FF : 0xFFA0C1FF)); w32(0x402C, sy); w32(0x4034, sy);
}
static int again(int cold) {
    if (bt) { delay_us(20); w32(0x18AC, 0); } w32(0x4004, wa); delay_us(10); w32(0x704C, 3); if (r32(0x4028) & 0x3000) { w32(0x402C, 0); w32(0x4000, 0x100); }
    w32(0x7000, cold ? 3 : 1); delay_us(50); w32(0x7000, 0); if (!bits(0x7000, 3, 0, 100000)) return stuck("starting over"); w32(0x4000, 0); if (bt) w32(0x7034, 2); return 0;
}
static int power(void) {
    w32(0x4004, wa); delay_us(10); w32(0x704C, 3); w32(0x7040, 0); delay_us(2); w32(0x7040, 1); if (!bits(0x7044, 63, 2, 100000)) return stuck("powering up");
    u32 v = r32(0x4020); int ver = (int)((v & 0xFFFC0000) >> 12); rev = v >> 8 & 15; if (ver == 0x1C0) kind = rev >= 4 ? K9580 : K9380;
    if ((v & 255) != 255 || ver != cards[kind].ver || rev < (kind == K9485 ? 1 : kind == K9462 ? 2 : kind == K9380 ? 3 : 0)) { kprintf("[wifi] an Atheros chip we don't know, %08x\n", v); strlcpy(where, "a chip we don't know", 40); return -ENODEV; } return again(0);
}
static int awake(void) {
    w32(0x4004, wa); delay_us(10); if (r32(0x7044) & 1 && power()) return -EIO; on32(0x704C, 1); delay_us(50); for (int i = 0; (r32(0x7044) & 63) != 2; i++) { if (i > 200 || gone) return stuck("waking up"); delay_us(50); on32(0x704C, 1); }
    off32(0x8004, B(18)); if (bt) w32(0x7034, 2); return 0;
}
static void sleep(void) {
    on32(0x8004, B(18)); if (bt) { off32(0x8240, 255); off32(0x828C, 255); off32(0x8244, 0xFFFFF); w32(0x183C, 0); delay_us(100); } off32(0x704C, 1); if (bt) delay_us(100); off32(0x7040, 1); delay_us(2); w32(0x4004, wa & ~B(14));
}
static void clocks(void) {
    if (small1) { m32(0x16184, B(16), 1); m32(0x16184, 0x3F80000, 0x40); m32(0x16184, 0x3C000000, 4); m32(0x16180, 0xF8000000, 5); m32(0x16180, 0x7FC0000, 0x58); m32(0x16180, 0x3FFFF, 0); m32(0x16184, 0xE000, 1); m32(0x16184, B(30), 1); m32(0x16184, B(18), 1); m32(0x16188, 0x3F800000, 6); m32(0x16184, B(16), 0); delay_us(1000); }
    w32(0x7014, 0x142C); delay_us(1000); w32(0x7048, 2 | 8);
}

// ---- what's burned in: its address, and how this one card differs from what they planned. Read backwards, from the end of the chip
static int ee_word(u32 o, u32 *v) { r32(0x2000 + o * 4); if (!bits(0x4084, B(16) | B(18), 0, 2000)) return 0; *v = r32(0x4084) & 0xFFFF; return 1; }
static int otp_word(u32 o, u32 *v) { r32(0x14000 + o * 4); if (!bits(0x15F18, 7, 4, 2000)) return 0; *v = r32(0x15F1C); return 1; }
static int burned(int otp, int at, u8 *o, int n) {
    static u32 v; static int have = -1; for (; n--; at--) { int k = otp ? at >> 2 : at >> 1, id = k | otp << 20; if (at < 0) return 0; if (id != have) { have = -1; if (!(otp ? otp_word((u32)k, &v) : ee_word((u32)k, &v))) return 0; have = id; } *o++ = (u8)(v >> (otp ? at & 3 : at & 1) * 8); } return 1;
}
static int patch(const u8 *p, int n) { u8 *o = (u8 *)&ee; int at = 0; for (int i = 0; i + 2 <= n; i += p[i + 1] + 2) { at += p[i]; int l = p[i + 1]; if (!l) continue; if (at + l > (int)sizeof ee || i + 2 + l > n) return 0; memcpy(o + at, p + i + 2, (u64)l); at += l; } return 1; }
static int template(int id) { if (id == 2) { memcpy(&ee, ath_cal0, sizeof ee); return 1; } for (const struct athcal *c = ath_cals; c->id; c++) if (c->id == id) { memcpy(&ee, ath_cal0, sizeof ee); return patch(c->p, c->n); } return 0; }
static int chain_of(int otp, int at) {      // a row of pieces, each one a small change to the one before
    static u8 b[2048]; int got = 0; memcpy(&ee, ath_cal0, sizeof ee);
    for (int i = 0; i < 100; i++) {
        u8 h[4], bl = otp ? 0 : 255; if (!burned(otp, at, h, 4) || (h[0] == bl && h[1] == bl && h[2] == bl && h[3] == bl)) break; int code = h[0] >> 5 & 7, ref = (h[0] & 31) | (h[1] >> 2 & 32), n = (h[1] << 4 & 0x7F0) | h[2] >> 4; if (n >= 1024 + 100 || !burned(otp, at - 4, b, n + 2)) break;
        u32 s = 0; for (int k = 0; k < n; k++) s += b[k]; if ((s & 0xFFFF) == (u32)(b[n] | b[n + 1] << 8)) { if (!code && n == (int)sizeof ee) { memcpy(&ee, b, sizeof ee); got = 1; } else if (code == 3 && (!ref || template(ref)) && patch(b, n)) got = 1; else kprintf("[wifi] a piece of the card's own data makes no sense (%d, %d, %d)\n", code, ref, n); } at -= n + 6;
    }
    return got;
}
static const char *from = "";
static void own(void) {
    u32 v; int top = 0; static const u16 at[] = { 2047, 1023, 511 }; for (int i = 0; i < 3 && !top; i++) if (ee_word(at[i], &v) && v) top = 4096 >> i;
    static const char *const nm[] = { "its EEPROM", "its fuses", "nowhere, so guessing" }; int src = 2; if ((top && chain_of(0, top - 1)) || chain_of(0, 0x3FF)) src = 0; else if (chain_of(1, kind == K9485 ? 0x1FF : 0x3FF)) src = 1; else template(kind == K9565 ? 15 : 2); from = nm[src];
    memcpy(me.mac, ee.mac, 6); if (!fine(me.mac)) { krand_bytes(me.mac, 6); me.mac[0] = (me.mac[0] & 0xFC) | 2; }
    int most = big ? 7 : kind == K9462 ? 3 : 1; txc = ee.chains >> 4 & most; rxc = ee.chains & 15 & most; if (big && r32(0x40D8) & B(17)) { txc &= 3; rxc &= 3; most = 3; } if (!txc) txc = most; if (!rxc) rxc = most; ncal = most == 7 ? 3 : most == 3 ? 2 : 1;
    me.two = small1 || !(ee.bands & 1); me.streams = (txc & (txc - 1)) && (rxc & (rxc - 1)) ? 2 : 1;
}

static int three(int lo, int m, int hi) { int f[] = { 5180, 5500, 5785 }, t[] = { lo, m, hi }; return near(main20(), f, t, 3); }

// ---- how this board is wired up
static void board(void) {
    const struct athband *b = five ? &ee.b5 : &ee.b2; static const u32 rx4[] = { 0x1610C, 0x1650C, 0x1690C };
    if (kind == K9485) m32(0x16284, 0xF000, b->bias); else if (bt) m32(0x1628C, 0x300, b->bias); else { m32(0x16288, 0x300, b->bias); m32(0x16290, 3, b->bias >> 2); m32(0x16290, 4, 1); if (ee.can & 0x80) { m32(0xA264, 0xFF00, b->frameon); m32(0xA264, 0xFF, b->frameon); } }
    m32(0xA288, bt ? 0xFFFFFF : 0xFFFF, (int)b->com); if (bt) { m32(0x20044, 0xFFF0, b->spdt); on32(0x20044, 1); } m32(0xA28C, 0xFFFFFF, (int)b->com2); m32(0xA284, 0xFFF, b->ant[0]); if (!small1) m32(0xB284, 0xFFF, b->ant[1]); if (big) m32(0xC284, 0xFFF, b->ant[2]);
    if (small1) { m32(0x9E28, 0x7E000000, ee.div & 63); m32(0x9E28, B(24), kind == K9485 && ee.div >> 6 & 1); m32(0x9FC0, B(13), ee.div >> 7); }
    if (ee.conf & 1) { static const u32 a[] = { 0x160C0, 6, 24, 0x160C4, 5, 32, 0x160CC, 23, 32 }; for (int k = 0; k < 9; k += 3) { u32 m = 0, v = 0; for (u32 i = a[k + 1]; i < a[k + 2]; i += 3) { m |= 7u << i; v |= 5u << i; } w32(a[k], (r32(a[k]) & ~m) | v); } }
    if (kind == K9380 && ee.conf & 0x40) for (int i = 0; i < 3; i++) m32(rx4[i], 0xC0000000, b->lna >> i * 2 & 3);
    if (ee.can & 0x10) {     // this board feeds the radio with its own little power supply
        if (kind == K9485) { u32 v = 5 << 1 | 7 << 4 | 2 << 8 | 2 << 14 | 6 << 17 | 1 << 20 | 3 << 24 | 1 << 28; int i = 0; for (; i < 100 && r32(0x16C44) & B(21); i++) { off32(0x16C44, B(21)); delay_us(10); } for (i = 0; i < 100 && r32(0x16C40) != v; i++) { w32(0x16C40, v); delay_us(10); } u32 s = (r32(0x16C44) & ~0xFFC00000u) | 4u << 26; for (i = 0; i < 100 && r32(0x16C44) != s; i++) { w32(0x16C44, s); delay_us(10); } on32(0x16C44, B(21)); delay_us(10); }
        else if (bt) w32(0x16340, ee.reg); else { off32(0x700C, 1); w32(0x7008, ee.reg); on32(0x700C, 1); }
    } else if (kind == K9485) { off32(0x16C44, B(21)); delay_us(10); on32(0x16C40, 1); delay_us(10); on32(0x16C44, B(21)); delay_us(10); } else if (bt) on32(0x16340, 1); else on32(0x7048, 4 | 8);
    for (int i = 0; i < 3; i++) if (txc >> i & 1) { u32 a = 0x9E18 + (u32)i * 0x1000; m32(a, 0x3F, five && ee.attlo[i] ? three(ee.attlo[i], b->att[i], ee.atthi[i]) : b->att[i]); m32(a, 0x1F000, five && ee.marlo[i] ? three(ee.marlo[i], b->margin[i], ee.marhi[i]) : b->margin[i]); }
    if (big && ee.conf & 0x10) m32(0x9E14, 0x3C00000, five ? three(ee.droplo, b->drop, ee.drophi) : b->drop);
    int th = (ee.conf >> 1 & 3) - 1; for (int i = 0; i < (big ? 3 : kind == K9485 ? 1 : 2); i++) { m32(rx4[i], B(29), th >= 0); m32(rx4[i], B(28), th == i); }
    if (ee.can & 0x40 && kind != K9485) { m32(0x16294, 0x7F000000, ee.caps[0] & 127); m32(0x16294, 0xFE0000, ee.caps[0] & 127); } if (big) { m32(0xA264, 0xFF000000, b->endoff); m32(0xA264, 0xFF0000, b->endoff); }
}

// ---- how loud. What the board can do, but never more than the strictest country allows
static int goal(const u8 *f, const u8 *p, int step, int n, int k, int at) { int x[8], y[8]; for (int i = 0; i < n; i++) { x[i] = mhz(f[i]); y[i] = p[i * step + k]; } return near(at, x, y, n); }
static int allowed(int f, int mode) {
    const u8 *ix = five ? ee.ci5 : ee.ci2, *fb = five ? ee.cf5[0] : ee.cf2[0], *pw = five ? ee.cp5[0] : ee.cp2[0]; int n = five ? 9 : 12, w = five ? 8 : 4, m = 63;
    for (int i = 0; i < n && ix[i]; i++) if ((ix[i] & 15) == mode) { int e = 63; const u8 *b = fb + i * w, *p = pw + i * w; for (int k = 0; k < w && b[k] != 255; k++) { if (mhz(b[k]) == f) { e = p[k] & 63; break; } if (k && f < mhz(b[k])) { if (mhz(b[k - 1]) < f && p[k - 1] >> 6) e = p[k - 1] & 63; break; } } if (!e) e = 60; m = MIN(m, e); } return m;
}
static void loudness(void) {
    int f = main20(), c = mid(), n = five ? 8 : 3, leg[4], cck[4] = { 0 }, a[14], b[14], x[8], y[8]; const struct athband *bd = five ? &ee.b5 : &ee.b2; int top = 40 - MAX(bd->gain, 0), k = __builtin_popcount((u32)txc); top = MAX(top - (k == 2 ? 6 : k == 3 ? 10 : 0), 0);
    int m = MIN(top, allowed(f, five ? 0 : 2)); for (int i = 0; i < 4; i++) leg[i] = MIN(m, goal(five ? ee.fleg5 : ee.fleg2, five ? ee.leg5[0] : ee.leg2[0], 4, n, i, f)); if (!five) { m = MIN(top, allowed(f, 1)); for (int i = 0; i < 4; i++) cck[i] = MIN(m, goal(ee.fcck, ee.cck[0], 4, 2, i, f)); }
    m = MIN(top, allowed(f, five ? 6 : 5)); for (int i = 0; i < 14; i++) a[i] = MIN(m, goal(five ? ee.f205 : ee.f202, five ? ee.h205[0] : ee.h202[0], 14, n, i, f)); m = MIN(top, allowed(c, five ? 8 : 7)); for (int i = 0; i < 14; i++) b[i] = MIN(m, goal(five ? ee.f405 : ee.f402, five ? ee.h405[0] : ee.h402[0], 14, n, i, c));
#define Q(a, p, q, r, s) w32(a, (u32)((p) & 63) << 24 | (u32)((q) & 63) << 16 | (u32)((r) & 63) << 8 | (u32)((s) & 63))
    w32(0xA458, 0); Q(0xA3C0, leg[0], leg[0], leg[0], leg[0]); Q(0xA3C4, leg[3], leg[2], leg[1], leg[0]); Q(0xA3C8, cck[0], cck[0], 0, cck[0]); Q(0xA3CC, cck[3], cck[2], cck[1], cck[0]); Q(0xA3E0, leg[0], cck[0], leg[0], cck[0]);
    Q(0xA3D0, a[3], a[2], a[1], a[0]); Q(0xA3D4, a[7], a[6], a[5], a[4]); Q(0xA3E4, a[11], a[10], a[9], a[8]); Q(0xA3E8, b[13], b[12], a[13], a[12]); Q(0xA3D8, b[3], b[2], b[1], b[0]); Q(0xA3DC, b[7], b[6], b[5], b[4]); Q(0xA3EC, b[11], b[10], b[9], b[8]); m = five ? leg[0] : cck[0]; w32(0x80E8, 0x3F3F0000 | (u32)m << 8 | (u32)m);
    // and what they measured when it left the factory
    for (int i = 0; i < 3; i++) {
        const struct athpier *p = five ? ee.p5[i] : ee.p2[i]; const u8 *pf = five ? ee.pf5 : ee.pf2; int t[8]; for (int j = 0; j < n; j++) { x[j] = mhz(pf[j]); y[j] = p[j].ref; t[j] = p[j].temp; } int r = near(f, x, y, n), h = near(f, x, t, n);
        if (!i) m32(0xA43C, 0xFF, h); if (!i || (i == 1 && kind != K9485) || (i == 2 && kind != K9485 && kind != K9462)) { m32(0xA420 + (u32)i * 0x1000, 0xFF0000, r); m32(0xA40C + (u32)i * 0x1000, 0x3000000, 3); }
    }
    int sl = bd->slope; if (five && ee.conf & 0x20) { for (int j = 0; j < 8; j++) { x[j] = mhz(ee.pf5[j]); y[j] = ee.slopes[j]; } sl = near(f, x, y, 8); } else if (five && ee.slopelo) sl = three(ee.slopelo, bd->slope, ee.slopehi); m32(0xA440, 0xFF, sl);
}

// ---- keeping its own crystals out of what it hears
static void whistles(void) {
    const u8 *sp = five ? ee.b5.spur : ee.b2.spur; int c = mid(), d = 0, reach = wide ? 19 : 10, hit = 0; off32(0x980C, 0xF0000000); w32(0x9818, 0); off32(0x982C, B(28)); off32(0x981C, 0x7FE01FF); off32(0x9C0C, 0xFFF); off32(0x9C10, 0xFFF); off32(0xA220, 0x1FFFF);
    for (int i = 0; i < 5 && sp[i] && !hit; i++) { d = mhz(sp[i]) - c; hit = d < reach && d > -reach; }
    if (hit) {
        int up = side == 1, sub = wide ? d < 0 ? up : !up : 0, sd = wide ? (d < 0 ? d + 10 : d - 10) * 512 / 11 : d * 512 / 11, ph = wide ? d * 131072 / 5 : d * 262144 / 5, ix = d * 16 / 5; if (ix < 0) ix--; ix &= 127;
        w32(0x9818, 3u << 30 | ((u32)sd & 0x3FF) << 20 | ((u32)ph & 0xFFFFF)); m32(0x982C, B(28), sub); m32(0x981C, 0xFF, 34); on32(0x981C, B(8) | B(17) | 0xFFu << 18); if (!five) on32(0x981C, B(26)); on32(0x980C, 0xF0000000); m32(0x9C0C, 0xFFF, ix << 5 | 12); m32(0x9C10, 0xFFF, ix << 5 | 12); m32(0xA220, 0x1FFFF, ix << 10 | 0xA0);
    }
    if (five) return; static const u16 a[] = { 2440, 2464 }, b[] = { 2420, 2440, 2464, 2480 }; int n = kind == K9485 ? 5 : kind == K9462 ? 2 : 4; reach = kind == K9462 ? 5 : reach; hit = 0; if (kind == K9485 && !ee.b2.spur[0]) return;
    for (int i = 0; i < n && !hit; i++) { if (kind == K9485 && !ee.b2.spur[i]) break; d = (kind == K9485 ? 2300 + ee.b2.spur[i] : kind == K9462 ? a[i] : b[i]) - c; hit = d < reach && d > -reach; }
    m32(0xA2C4, 0x3C0, hit ? 7 : 5); if (hit) { m32(0x9FCC, 0x1FE, 0x7F); m32(0x9FCC, 0x60000000, 2); } m32(0x9FCC, 1, hit); m32(0x9FCC, 0x1FFFFE00, hit ? d * 524288 / 11 & 0xFFFFF : 0);
}

// ---- its two halves are never quite alike. It plays itself a tone, and we work out what to correct
static int s12(u32 v) { v &= 0xFFF; return v > 0x800 ? (int)v - 0x1000 : (int)v; }
static int len2(int a, int b) { a = a < 0 ? -a : a; b = b < 0 ? -b : b; int h = MAX(a, b), l = MIN(a, b); return h - h / 32 + l / 8 + l / 4; }
static int crooked(const u32 *q, int *mag, int *phs) {
    int d[4], s[4], x[4], m[4], p[4]; const int one = 1 << 15; d[0] = s12(q[0]); s[0] = q[0] >> 12 & 0xFFF; x[0] = s12(q[0] >> 24 | q[1] << 8); d[1] = s12(q[1] >> 4); s[1] = q[2] & 0xFFF; x[1] = s12(q[2] >> 12); d[2] = s12(q[2] >> 24 | q[3] << 8); s[2] = q[3] >> 4 & 0xFFF; x[2] = s12(q[4]); d[3] = s12(q[4] >> 12); s[3] = (q[4] >> 24 | q[5] << 8) & 0xFFF; x[3] = s12(q[5] >> 4);
    for (int i = 0; i < 4; i++) { if (!s[i] || s[i] <= d[i] || s[i] <= x[i]) return 0; m[i] = d[i] * one / s[i]; p[i] = x[i] * one / s[i]; } if (s[0] <= 1024 || s[0] > 2047) return 0;
    int s1 = (m[0] - m[1]) * 256 / 32, c1 = (p[1] - p[0]) * 256 / 32, s2 = (m[2] - m[3]) * 256 / 32, c2 = (p[3] - p[2]) * 256 / 32, l1 = len2(c1, s1), l2 = len2(c2, s2); if (!l1 || !l2) return 0; s1 = (int)((s64)s1 * one / l1); c1 = (int)((s64)c1 * one / l1); s2 = (int)((s64)s2 * one / l2); c2 = (int)((s64)c2 * one / l2);
    int f1 = c1 - c2, f3 = s1 - s2, f2 = (int)((s64)f1 * f1 / one) + (int)((s64)f3 * f3 / one); if (!f2) return 0; s64 mt = ((s64)f1 * (m[0] - m[2]) + (s64)f3 * (p[0] - p[2])) / f2, pt = ((s64)f3 * (m[2] - m[0]) + (s64)f1 * (p[0] - p[2])) / f2; if (mt == one) return 0;
    int g = (int)(mt * one / (one - mt) * 128 / one), h = (int)(-pt * 256 / one); *mag = MAX(-63, MIN(g, 63)); *phs = MAX(-63, MIN(h, 63)); return 1;
}
static int tones(int (*mg)[8][3], int (*ph)[8][3], int turn) {
    int n = (int)(r32(0xA68C) >> 1 & 31); n = MIN(n, 8); for (int c = 0; c < ncal; c++) if (txc >> c & 1) for (int i = 0; i < n; i++) {
        u32 q[6]; if (r32(0xA68C + (u32)c * 0x1000) & 1) return 0; for (int j = 0; j < 3; j++) { u32 a = (c == 0 ? 0x9B00u : c == 1 ? 0xAB00u : 0xBB00u) + 4 * (u32)(3 * i + j); off32(0xA370, 8); q[j * 2] = r32(a); on32(0xA370, 8); q[j * 2 + 1] = r32(a) & 0xFFFF; }
        if (!crooked(q, &mg[c][i][turn], &ph[c][i][turn])) return 0;
    }
    return n;
}
static int middle(int *v) { int a = v[0], b = v[1], c = v[2]; return MAX(MIN(a, b), MIN(MAX(a, b), c)); }
static void lone(int (*v)[3], int n, int far) {      // one that's way off from all the others was a hiccup
    if (n < 2) return; int hi = 0, lo = 0, s = 0; for (int i = 0; i < n; i++) { s += v[i][0]; if (v[i][0] > v[hi][0]) hi = i; if (v[i][0] < v[lo][0]) lo = i; } if (v[hi][0] - v[lo][0] <= far) return; int a = s / n, w = v[hi][0] - a > a - v[lo][0] ? hi : lo; v[w][0] = (s - v[w][0]) / (n - 1);
}
static int straight, rxiq, rxiqch; static u32 rxiqv[3];
static void correct(int (*mg)[8][3], int (*ph)[8][3], int n) {
    for (int c = 0; c < ncal; c++) if (txc >> c & 1) { lone(mg[c], n, 11); lone(ph[c], n, 10); for (int i = 0; i < n; i++) m32((kind == K9485 ? 0xA5D0u : 0xA650u) + (u32)(i / 2) * 4 + (u32)c * 0x1000, i & 1 ? 0xFFFC000 : 0x3FFF, (mg[c][i][0] & 127) << 7 | (ph[c][i][0] & 127)); }
    on32(0x98B0, B(31)); on32(0x98DC, B(29)); straight = n;
}
static int measure(int iq, int cl) {
    static int mg[3][8][3], ph[3][8][3]; int cm = big ? ncal == 3 ? 7 : 3 : kind == K9462 ? 3 : 1, during = 0, ok = 0, n = 0; w32(0xA2A0, (u32)cm); w32(0xA2C0, (u32)cm); if (cl) on32(0xA2D8, 2); straight = 0;
    if (iq) { m32(0xA648, 0x1FC0000, 32); if (!big) during = ok = r32(0xA644) >> 31; else { off32(0xA458, 1); on32(0xA640, 1); ok = bits(0xA640, 1, 0, 100000); } }
    w32(0xA20C, 0); delay_us(5); w32(0xA20C, 1); on32(0xA2C4, 1); if (!bits(0xA2C4, 1, 0, 200000)) return stuck("measuring itself");
    if (!iq || !ok) return 0; if (during) { n = tones(mg, ph, 0); if (n) correct(mg, ph, n); return 0; }
    for (int t = 0; t < 3; t++) { on32(0xA2C4, 1); if (!bits(0xA2C4, 1, 0, 200000)) return stuck("measuring itself again"); n = tones(mg, ph, t); if (!n) return 0; }
    for (int c = 0; c < 3; c++) for (int i = 0; i < n; i++) { mg[c][i][0] = middle(mg[c][i]); ph[c][i][0] = middle(ph[c][i]); } correct(mg, ph, n); return 0;
}
// the hearing half gets measured on what's in the air, that takes a while and happens on the side
static void ears(void) {
    if (rxiq == 2) return; if (!rxiq) { m32(0x980C, 0xF000, 10); w32(0xA2C8, 0); on32(0x980C, B(16)); rxiq = 1; return; } if (r32(0x980C) & B(16)) return; rxiq = 2;
    for (int i = 0; i < ncal; i++) if (rxc >> i & 1) {
        u32 b = (u32)i * 0x1000, pi = r32(0x98C0 + b), pq = r32(0x98C4 + b), id, qd; int x = (int)r32(0x98C8 + b), neg = x < 0; u32 ux = neg ? 0u - (u32)x : (u32)x; id = (pi / 2 + pq / 2) / 256; qd = pq / 64; if (!id || !qd) continue; int ic = (int)MIN(ux / id, 63u), qc = (int)MIN(pi / qd, 200u) - 64; if (!neg) ic = -ic; qc = MAX(-63, MIN(qc, 63)); m32(0x98DC + b, 0x3F80, ic); m32(0x98DC + b, 0x7F, qc); rxiqv[i] = r32(0x98DC + b) & 0x3FFF;
    }
    rxiqch = ch; on32(0x98DC, B(14));
}
// ---- how quiet it is when nobody talks. Whatever's louder than that is somebody
static int hush[2][3];
static void quiet(int fresh) {
    int nom = kind == K9462 ? -127 : five ? -115 : -110, lo = kind == K9462 ? -127 : -125, hi = five ? -100 : -95; if (fresh) for (int i = 0; i < 6; i++) hush[i / 3][i % 3] = nom; else if (r32(0xA2C4) & 2) return;
    int k = small1 ? 1 : big ? 3 : 2; for (int e = 0; e < 2; e++) for (int i = 0; i < k; i++) {
        u32 a = (e ? 0x9830u : 0x9E1Cu) + (u32)i * 0x1000; if (!fresh && (!e || wide)) { int v = (int)(r32(a) >> (e ? 16 : 20) & 0x1FF); if (v > 255) v -= 512; v = MAX(lo, MIN(v, hi)); hush[e][i] = (hush[e][i] * 3 + v) / 4; } w32(a, (r32(a) & ~0x1FFu) | ((u32)hush[e][i] << 1 & 0x1FF));
    }
    off32(0xA2C4, B(15) | B(17)); on32(0xA2C4, 2); bits(0xA2C4, 2, 0, 20000); for (int e = 0; e < 2; e++) for (int i = 0; i < k; i++) { u32 a = (e ? 0x9830u : 0x9E1Cu) + (u32)i * 0x1000; w32(a, (r32(a) & ~0x1FFu) | ((u32)-50 << 1 & 0x1FF)); } on32(0xA2C4, B(15)); on32(0xA2C4, B(17)); on32(0xA2C4, 2);
}

// ---- the queues, five to send and two to hear
static struct rxq { struct dma_buf b[128]; int n, at, skip; u32 reg; } rq[2] = { { .n = 16, .reg = 0x74 }, { .n = 128, .reg = 0x78 } };
static struct dma_buf st; static int sat;
#define NST 512
static int memory(void) {
    if (st.virt) return 0; for (int i = 0; i < 5; i++) if (dma_alloc((NF + 1) * 2048, &q[i].b) || dma_alloc((NF + 1) * 128, &q[i].d)) return -ENOMEM; for (int k = 0; k < 2; k++) for (int i = 0; i < rq[k].n; i++) if (dma_alloc(4096, &rq[k].b[i])) return -ENOMEM; if (dma_alloc(NST * 36, &st)) return -ENOMEM;
    if ((st.phys | rq[1].b[127].phys | q[4].b.phys) >> 32) { kprintf("[wifi] the memory we got is out of the card's reach\n"); return -ENOMEM; } return 0;
}
static void rx_arm(struct rxq *r, int i) { memset(r->b[i].virt, 0, 48); __asm__ volatile("" ::: "memory"); w32(r->reg, (u32)r->b[i].phys); }
static void rx_on(void) { for (int k = 0; k < 2; k++) { rq[k].at = rq[k].skip = 0; for (int i = 0; i < rq[k].n; i++) rx_arm(&rq[k], i); } w32(8, 0); off32(0x8048, B(5) | B(25)); }

// ---- the whole radio, from nothing to listening on a channel
static int radio(void) {
    int col = five ? wide ? 2 : 1 : wide ? 3 : 4, rxg = ee.gains & 15, txg = ee.gains >> 4; u32 v, ant; if (awake()) return -EIO; ant = r32(0x8058); w32(0xA20C, 0); if (again(r32(0x840) || r32(8) & 12) || awake()) return -EIO; clocks(); w32(0xA208, five ? 4 | 0x100 : 4); on32(0x405C, B(17));
    load(T->soc0, col); load(T->bb0, col); load(T->mac1, col); load(T->bb1, col); load(T->rad1, col); load(T->soc2, col); load(T->mac2, col); load(T->bb2, col); load(T->rad2, col); load(T->ant2, col);
    if (kind != K9485) {     // give the three tuners a kick, some boards start up with one hanging
        static const u32 a[] = { 0x16104, 0x16504, 0x16904 }; int n = big ? 3 : kind == K9462 ? 2 : 1; for (int i = 0; i < n; i++) on32(a[i], 12); delay_us(200); for (int i = 0; i < n; i++) off32(a[i], 4); delay_us(1); for (int i = 0; i < n; i++) on32(a[i], 4); delay_us(200); m32(0x160AC, 0x780000, 15); for (int i = 0; i < n; i++) off32(a[i], 12); delay_us(1);
    }
    if (rxg > 3 || !T->rx[rxg]) rxg = 0; load(T->rx[rxg], col); if (rxg == 2 && T->mixc) { load(T->mixc, col); load(T->mixp, col); } if (rxg > 1) load(T->xlna, col); if (txg > 6 || !T->tx[txg]) txg = 0; load(T->tx[txg], col); if (five) load(T->fast, col); if (ch == 14) load(T->jp, col);
    on32(0x8048, B(5) | B(25)); w32(0x8344, (r32(0x8344) & ~B(6)) | B(3) | B(17)); v = r32(0xA204) | 0x40 | 0x200 | 0x80 | (wide ? 4 : 0); v &= ~(B(10) | (wide ? 0 : 0x14u)); if (wide && side == 2) v |= 16; else v &= ~16u; w32(0xA204, v); w32(0x8318, (u32)(wide ? 1 : 0)); w32(0x64, 25 << 16); w32(0x6C, 15 << 16);
    if (txc == 5 || rxc == 5) on32(0xA34C, 0x40); w32(0xA2A0, (u32)rxc); w32(0xA2C0, (u32)rxc); w32(0x832C, (u32)txc); loudness(); int iq = kind == K9462 || kind == K9565 ? r32(0xA644) >> 31 : 1, cl = kind == K9462 || kind == K9565 ? r32(0xA2D8) >> 1 & 1 : 1; slope(0x9808, 0x9C14); whistles(); board(); if (gone) return -EIO;
    ourselves();
     w32(0x8058, ant ? ant : 1); name(home ? who.aid : 0); w32(0x80, ~0u); m32(0x8018, 0xFF00, 7); m32(0x8018, 0x1F000000, 8); on32(0x83C8, 0x11);
    int f = mid(); u32 sel = five ? (u32)(f * 0x8000 / 15) >> 1 : small1 ? (u32)(f * 4 / 120) << 17 | (u32)(f * 4 % 120 * 0x20000 / 120) : (u32)((u64)f * 0x10000 / 15); w32(0xA340, five ? 0 : B(29)); m32(0x1608C, 2, 1); w32(0x16098, sel << 2 | B(30)); w32(0x16098, sel << 2 | 3u << 30);
    turns(); w32(0xA44, 1); if (slowslot && !five) { u32 us = TICKS; w32(0x1070, 20 * us); v = r32(0x8014); w32(0x8014, v + 11 * us * 0x10001); } w32(0xA0, 0x800000 | 0x80000000 | 0x1000000 | 0x40 | 0x100 | 0x800 | 4 | 0x20 | 1); if (r32(0x4028)) w32(0x4028, ~0u);
    w32(0x8118, 0x100AA); w32(0x811C, 0x3210); w32(0x8108, 2 | 5 << 4); w32(0x81EC, 255); for (u32 i = 0; i < 4; i++) w32(0x81F0 + i * 4, ~0u); on32(0x8004, B(29)); m32(0x30, 7, 5); m32(0x30, 0x3F0, 8); m32(0x34, 7, 5); w32(0x8114, 0x200); w32(0x8340, 0x700); memset(st.virt, 0, NST * 36); sat = 0; w32(0x830, (u32)st.phys); w32(0x834, (u32)st.phys + NST * 36); m32(0x18, 0xF, 1); m32(0x18, 0x3F00, 1); w32(0x60, 4096 - 48);
    w32(0x4088, 8); w32(0x68, 2); w32(0x20, 0); w32(0x2C, 250 | 1000 << 16); if (bt) for (u32 i = 0; i < 4; i++) w32(0x18B0 + i * 4, ~0u); msi = (r32(0x40A4) | B(25)) & (kind == K9485 ? 0xFFA0C9FF : 0xFFA0C1FF);
    v = r32(0xA254) & 0x3FFF; w32(0xA20C, 1); delay_us((int)(v / 10) + 100); if (measure(iq, cl)) return -EIO; w32(0xA2A0, (u32)rxc); w32(0xA2C0, (u32)rxc); on32(0x1F04, 3);
    rxiq = 0; if (rxiqch == ch) { for (int i = 0; i < ncal; i++) if (rxc >> i & 1) m32(0x98DC + (u32)i * 0x1000, 0x3FFF, (int)rxiqv[i]); on32(0x98DC, B(14)); rxiq = 2; } quiet(1); return gone ? -EIO : 0;
}
static void deaf(void) {      // stop listening, and drop what it was about to say
    live = 0; ints(0); on32(0x8048, B(5) | B(25)); bits(0x806C, 0x1F00000, 0, 2000); u32 m = r32(0x58); w32(0x58, 8 << 5 | 1 << 15); bits(0xFC, 0xF00, 0, 2000); w32(0x58, m); w32(8, 0x20); bits(8, 12, 0, 10000); if (!busy()) return;
    w32(0x880, 0x3FF); on32(0x8120, B(18) | B(24)); on32(0x8048, B(20) | B(22)); on32(0x10F0, B(28)); for (int i = 0; i < 100 && busy() && !gone; i++) delay_us(100); off32(0x8120, B(18) | B(24)); off32(0x8048, B(20) | B(22)); off32(0x10F0, B(28)); w32(0x880, 0);
}

static void ship(int k, struct job *j) {
    struct lane *l = &q[k]; struct shot o = plan(l, j);
    for (int i = 0; i < j->n; i++) {
        u32 x = j->i[i], *w = (u32 *)l->d.virt + x * 32, s = 0, q_ = o.rts ? 0x80008000 : 0; struct fr *f = &l->f[x]; u8 *p = ready(l, x); int fl = f->n + 4, last = i + 1 == j->n; memset(w, 0, 96);
        w[0] = 0x168Cu << 16 | 3u << 14 | (u32)k << 8 | (bt ? 0x18 : 0x17); w[1] = last ? 0 : (u32)l->d.phys + j->i[i + 1] * 128u; w[2] = (u32)l->b.phys + (u32)(p - (u8 *)l->b.virt); w[3] = (u32)(f->n + (f->h & 2)) << 16; for (int m = 0; m < 10; m++) s += w[m]; w[10] = x << 16 | (((s & 0xFFFF) + (s >> 16)) & 0xFFFF);
        w[11] = (u32)fl | 63u << 16 | B(24) | B(29) | (o.rts ? B(22) : 0); w[12] = (o.multi ? B(24) : 0) | (j->agg ? B(30) | (last ? 0 : B(29)) : 0); w[13] = B(15) | (u32)j->t[0] << 16 | (u32)j->t[1] << 20 | (u32)j->t[2] << 24 | (u32)j->t[3] << 28; for (int m = 0; m < 4; m++) w[14] |= code(j->r[m]) << m * 8;
        w[15] = o.dur[0] | o.dur[1] << 16 | q_; w[16] = o.dur[2] | o.dur[3] << 16 | q_; w[17] = (j->agg ? j->bytes : 0) | (u32)(j->agg && !last ? breath(fl, j->r[0]) : 0) << 18; w[18] = o.pr | o.rr << 20; w[19] = B(29); w[20] = w[21] = w[22] = 63u << 24;
    }
    j->at = now_ns(); __asm__ volatile("" ::: "memory"); w32(0x800 + (u32)k * 4, (u32)l->d.phys + j->i[0] * 128u); nsent += j->n; if (j->agg) { nbunch++; nbunched += j->n; }
}
static void landed(volatile u32 *s) {
    int k = s[0] >> 8 & 15; if (k > 4 || !q[k].nj) { nodd++; return; } struct job *j = &q[k].j[0]; u32 w2 = s[2], w3 = s[3], w8 = s[8]; if (s[1] >> 16 != j->i[j->n - 1] && s[1] >> 16 != j->i[0]) nodd++;
    if (w3 & B(18)) kprintf("[wifi] the card didn't understand what to send\n");
    u32 map[2] = { s[5], s[6] }; settle(k, w3 & 1, w2 >> 30 & 1, (w3 & (B(2) | B(16) | B(17))) != 0, (w3 & (B(2) | B(3))) != 0, w8 >> 1 & 0xFFF, map, w8 >> 21 & 3, w3 >> 8 & 15);
}

// ---- hearing, and everything else it has to say
static int heard(struct rxq *r, int patience) {
    int n = 0; for (; n < patience && live; n++) {
        volatile u32 *s = r->b[r->at].virt; if (s[0] >> 16 != 0x168C || s[0] & 0xC000 || !(s[11] & 1)) break; __asm__ volatile("" ::: "memory"); u32 len = s[2] & 0xFFF, more = s[2] >> 12 & 1, w11 = s[11]; u8 *f = (u8 *)s + 48; int rs = (signed char)(s[5] >> 24), rate = uncode((int)(s[1] >> 24));
        if (r->skip || more) { r->skip = (int)more; nodd++; } else if (!(w11 & 2)) nbent++; else if (len >= 14 && len <= 4048) { len -= 4; if ((f[0] & 0x0C) == 8) { u32 h = (u32)hlen(f); if (h & 2 && len > h + 2) { memmove(f + 2, f, h); f += 2; len -= 2; } } nheard++; wl_rx(f, len, rs == -128 || rs > 90 ? 1 : MAX(rs, 0) - 95, rate); }
        if (!live) return n; rx_arm(r, r->at); r->at = (r->at + 1) % r->n;
    } return n;
}
static void irq(struct registers *r) { (void)r; irqs++; g_wlirq++; if (live) { w32(0x40D4, 0); w32(0x24, 0); } }
static void poll(void) {
    if (!live) return; u32 sy = r32(0x4028), is = r32(0xC0); if (gone) return; if (sy) { w32(0x4028, sy); r32(0x4028); if (sy & 0x1020) { stuck("the card lost its grip on memory"); me.bad = 1; return; } } (void)is;
    for (int turn = 0; turn < 4 && live; turn++) {
        int some = heard(&rq[0], 16) + heard(&rq[1], 64); for (int i = 0; i < 64 && live; i++) { volatile u32 *s = (u32 *)st.virt + sat * 9; if (s[0] >> 16 != 0x168C || !(s[8] & 1)) break; __asm__ volatile("" ::: "memory"); u32 c[9]; for (int m = 0; m < 9; m++) c[m] = s[m]; for (int m = 0; m < 9; m++) s[m] = 0; sat = (sat + 1) % NST; landed(c); some++; } if (!some) break;
    }
    if (live) ints(1);
}

// ---- up and down, on and off a network
static int start(void) {
    where[0] = 0; me.bad = 0; gone = ones = 0; live = looking = home = 0; int r = memory(); if (r) return r; u64 t = now_ns(); pci_write16(&pd, 4, pci_read16(&pd, 4) | 6); lanes_off(1); if (r32(0x4020) == ~0u && r32(0x7044) == ~0u) { gone = 1; return stuck("saying hello, the card isn't there"); }
    if ((r = power())) return r; static int known; if (!known) {
        big = kind == K9380 || kind == K9580; bt = kind == K9462 || kind == K9565; small1 = kind == K9485 || kind == K9565; T = kind == K9485 ? &ath_9485 : kind == K9462 ? rev >= 3 ? &ath_9462b : &ath_9462 : kind == K9565 ? &ath_9565 : kind == K9380 ? &ath_9380 : &ath_9580; if (bt) w32(0x7034, 2); own(); known = 1;
        kprintf("[wifi] %s rev %d, settings from %s (version %d, template %d), antennas %d out %d in, %s\n", cards[kind].name, rev, from, ee.ver, ee.tmpl, __builtin_popcount((u32)txc), __builtin_popcount((u32)rxc), me.two ? "2.4 GHz only" : "2.4 and 5 GHz");
    }
    if (kind == K9462) wa &= ~B(14); if (chan(1, 0, 0, 1)) { stop(); return -EIO; } kprintf("[wifi] up in %lu ms, %d corrections\n", (now_ns() - t) / 1000000, straight); return 0;
}
static int tell(char *b, int n) { return report(b, n, cards[kind].name, from, straight, rxiq, hush[0][0]); }
static struct wl me = { .chip = chip, .wide = 1, .small = 1, .streams = 1, .start = start, .stop = stop, .chan = chan, .tune = tune, .scan = scan, .aim = aim, .join = join, .tick = tick, .slot = slot, .send = send, .poll = poll, .tell = tell, .rate = rate };
struct wl *ath_find(void) {
    static struct pci_dev all[64]; int n = pci_list(all, 64), k = -1; struct pci_bar b; for (int i = 0; i < n && k < 0; i++) if (all[i].vendor == 0x168C) for (u32 c = 0; c < ARRLEN(cards); c++) if (cards[c].id == all[i].device) { kind = cards[c].kind; pd = all[i]; k = i; break; } if (k < 0) return 0;
    if (!reach(&b)) return 0;
    wa = r32(0x4004) | B(14) | B(17); snprintf(chip, 40, "Atheros %s", cards[kind].name); kprintf("[wifi] %s (%04x), sold as %04x:%04x, window %lu KB\n", chip, pd.device, pci_read16(&pd, 0x2C), pci_read16(&pd, 0x2E), b.size >> 10);
    msi_install(MSI_VECTOR_BASE + 10, irq); if (pci_msi_enable(&pd, MSI_VECTOR_BASE + 10)) { me.mute = 1; kprintf("[wifi] no interrupts for it, looking by hand\n"); } return &me;
}
