// Being on a Wi-Fi network: hearing them, getting in, staying in, and turning their packets into ours. The card itself is behind wl.h.
#include "netif.h"
#include "net.h"
#include "wl.h"
#include "wpa.h"
#include "driver.h"
int pci_nth(int cls, int sub, int nth, struct pci_dev *o);
#define LE(p) ((u32)((p)[0] | (p)[1] << 8))
#define S 1000000000ull
struct wl *g_wl; int g_wlirq; static struct waitq wq; static struct netif nif;

// ---- who's out there
enum { SEC_OPEN, SEC_WPA2, SEC_OLD, SEC_WPA3, SEC_WORK, SEC_MIX };      // the first two are ours to join
struct bss { u8 id[6], sl, ch, mid, wide, side, sec, ht, h40, sgi, dens, amp, vht, prot, slow, wmm, acm; char ssid[33]; int dbm; u16 cap, bi, mcs, vmcs; u32 rates, edca[4]; u64 seen; };
static struct bss all[96]; static int nall; static u64 scanned;
struct known { char ssid[33], pass[65]; u8 sl, pmk[32], ready, bad, file; int fails; u64 later; };
static struct known kn[48], fresh; static int nkn;             // fresh: what somebody just asked us to join
// ---- where we are
enum { NONE, FINDING, JOINING, ON }; static int state, off, away, plain, up, leave, moved; static const char *why = ""; static struct bss at; static struct known *me; static u64 heard, said, since; static u16 aid; static int dbm, nrx, nlost, nbad;
static int wrote, askscan, reread, asked, m1s, authst, assst, kicked; static u8 only[33]; static int onlyl;
struct key { u8 rk[176]; int on; u64 pn, rpn[17]; } __attribute__((aligned(16)));
static struct key tk, gk[4]; static u8 ptk[48], snonce[32], replay[8]; static int g4;
static struct { u8 on, tries, agg; u32 n; u64 asked; } bat[8];       // sending bundles
struct held { u8 *f; u32 n; u64 pn; }; static struct ba { int on, held; u16 head, win; u64 since; struct held h[64]; } bar[8];   // receiving them, they come in any order
static u16 sn[9], last[17]; static struct { u32 n; u8 b[600]; } eq[6]; static int eqh, eqt;
static struct wait1 { struct wait1 *next; u32 n; u8 b[]; } *line; static int nline;

static void nap(int ms) { u64 end = now_ns() + (u64)ms * 1000000; while (now_ns() < end) sleep_on(0, end); }
static int until(int *v, int ms) { u64 end = now_ns() + (u64)ms * 1000000; while (*v < 0 && now_ns() < end && !g_wl->bad && !kicked) sleep_on(&wq, end); return *v; }

// ---- CCMP. The counter and the checksum go through the AES unit side by side
static int fast = -1;
static void two(const struct key *k, void *a, void *b) {
    if (!fast) { aes128_encrypt((const aes128_ctx *)k->rk, a, a); aes128_encrypt((const aes128_ctx *)k->rk, b, b); return; }
#define R(o) "aesenc " #o "(%0),%%xmm0; aesenc " #o "(%0),%%xmm1;"
    __asm__ volatile("movups (%1),%%xmm0; movups (%2),%%xmm1; pxor (%0),%%xmm0; pxor (%0),%%xmm1;" R(16) R(32) R(48) R(64) R(80) R(96) R(112) R(128) R(144) "aesenclast 160(%0),%%xmm0; aesenclast 160(%0),%%xmm1; movups %%xmm0,(%1); movups %%xmm1,(%2)" :: "r"(k->rk), "r"(a), "r"(b) : "memory");
}
static void mix(void *a, const void *b) { u64 x, y; memcpy(&x, a, 8); memcpy(&y, b, 8); x ^= y; memcpy(a, &x, 8); memcpy(&x, (u8 *)a + 8, 8); memcpy(&y, (const u8 *)b + 8, 8); x ^= y; memcpy((u8 *)a + 8, &x, 8); }
// f is the frame's header, p and n what's to be hidden. The 8 byte checksum comes out in mic
static void ccm(const struct key *k, const u8 *f, u64 pn, u8 *p, u32 n, u8 *mic, int seal) {
    u8 sv[32], x[16], c[16], s0[16], z[16], ad[32] = { 0 }; int qos = (f[0] & 0x8C) == 0x88; u32 al = qos ? 24 : 22;
    if (fast < 0) { u32 a, b, cc, d; cpuid(1, 0, &a, &b, &cc, &d); fast = cc >> 25 & 1; }
    if (fast) __asm__ volatile("movups %%xmm0,(%0); movups %%xmm1,16(%0)" :: "r"(sv) : "memory");
    ad[1] = (u8)al; ad[2] = f[0] & 0x8F; ad[3] = (f[1] & (qos ? 0x47 : 0xC7)) | 0x40; memcpy(ad + 4, f + 4, 18); ad[22] = f[22] & 15; ad[23] = 0; if (qos) ad[24] = f[24] & 15;
    x[0] = 0x59; x[1] = qos ? ad[24] : 0; memcpy(x + 2, f + 10, 6); for (int i = 0; i < 6; i++) x[8 + i] = (u8)(pn >> (40 - i * 8)); memcpy(c, x, 14); c[0] = 1; memcpy(s0, c, 14); s0[14] = s0[15] = 0; x[14] = (u8)(n >> 8); x[15] = (u8)n;
    two(k, x, s0); mix(x, ad); two(k, x, z); mix(x, ad + 16);
    for (u32 i = 1; n; i++) {
        u32 m = MIN(n, 16u); u8 t[16], s[16]; memcpy(s, c, 14); s[14] = (u8)(i >> 8); s[15] = (u8)i; two(k, x, s); if (m < 16) memset(t, 0, 16); memcpy(t, p, m);
        if (seal) mix(x, t); mix(t, s); if (m < 16) memset(t + m, 0, 16 - m); if (!seal) mix(x, t); memcpy(p, t, m); p += m; n -= m;
    }
    two(k, x, z); mix(x, s0); memcpy(mic, x, 8); if (fast) __asm__ volatile("movups (%0),%%xmm0; movups 16(%0),%%xmm1" :: "r"(sv) : "memory");
}
static void key_set(struct key *k, const u8 *b) { memset(k, 0, sizeof *k); aes128_init((aes128_ctx *)k->rk, b); k->on = 1; }

// ---- reading what they say about themselves
static void rsn(struct bss *b, const u8 *d, u32 l) {
    static const u8 o[] = { 0, 0x0F, 0xAC }; u32 i, n; int ccmp = 0, psk = 0, sae = 0, work = 0, cap = 0; b->sec = SEC_OLD; if (l < 8) return;
    for (n = LE(d + 6), i = 8; n && i + 4 <= l; n--, i += 4) if (!memcmp(d + i, o, 3) && d[i + 3] == 4) ccmp = 1;
    if (i + 2 <= l) for (n = LE(d + i), i += 2; n && i + 4 <= l; n--, i += 4) if (!memcmp(d + i, o, 3)) { int k = d[i + 3]; if (k == 2) psk = 1; else if (k == 8 || k == 24) sae = 1; else if (k == 1 || k == 5 || k == 12) work = 1; }
    if (i + 2 <= l) cap = (int)LE(d + i);
    b->sec = psk && ccmp && !(cap & 64) ? d[5] == 4 ? SEC_WPA2 : SEC_MIX : sae ? SEC_WPA3 : work ? SEC_WORK : SEC_OLD;
}
static const u8 rt[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
static u32 ac(int aifsn, int cw, int txop, const struct bss *b) { return (u32)txop << 16 | (u32)cw << 8 | (u32)(aifsn * (b->slow ? 20 : 9) + (b->ch > 14 ? 16 : 10)); }
static void beacon(const u8 *f, u32 n, int lvl) {
    if (n < 36) return; struct bss b = { 0 }; const u8 *p = f + 36, *e = f + n; memcpy(b.id, f + 16, 6); b.bi = (u16)LE(f + 32); b.cap = (u16)LE(f + 34); b.sec = b.cap & 16 ? SEC_OLD : SEC_OPEN; int sec2 = 0, vw = 0, vc = 0, go = 0, w = 0; const u8 *wm = 0;
    for (; p + 2 <= e && p + 2 + p[1] <= e; p += 2 + p[1]) {
        const u8 *d = p + 2; u32 l = p[1];
        switch (p[0]) {
        case 0: if (l <= 32) { memcpy(b.ssid, d, l); b.sl = (u8)l; } break;
        case 1: case 50: for (u32 i = 0; i < l; i++) for (int r = 0; r < 12; r++) if ((d[i] & 127) == rt[r]) b.rates |= 1u << r; break;
        case 3: if (l) b.ch = d[0]; break;
        case 37: case 60: go = 1; break;                                 // they're about to change channel
        case 42: if (l && d[0] & 2) b.prot = 1; break;
        case 45: if (l >= 26) { u32 c = LE(d); b.ht = 1; b.h40 = c >> 1 & 1; b.sgi |= c >> 5 & 3; b.dens = d[2] >> 2 & 7; b.amp = d[2] & 3; b.mcs = (u16)LE(d + 3); } break;
        case 48: rsn(&b, d, l); break;
        case 61: if (l >= 22) { if (!b.ch) b.ch = d[0]; sec2 = d[1] & 3; if ((d[2] & 3) == 1 || (d[2] & 3) == 3) b.prot = 1; } break;
        case 191: if (l >= 12) { u32 m = LE(d + 4) & 3; b.vht = m != 3; b.vmcs = m == 2 ? 0x3FF : m == 1 ? 0x1FF : 0xFF; if (d[0] & 32) b.sgi |= 4; } break;
        case 192: if (l >= 3) { vw = d[0]; vc = d[1]; } break;
        case 221: if (l >= 24 && !memcmp(d, "\x00\x50\xF2\x02\x01", 5)) wm = d + 8; else if (l >= 7 && !memcmp(d, "\x00\x50\xF2\x02", 4)) b.wmm = 1; break;
        }
    }
    if (!b.ch || b.ch > 177) return; int five = b.ch > 14; b.mid = b.ch;
    if (five && b.ht && b.h40 && (sec2 == 1 || sec2 == 3)) { b.wide = 1; b.mid = (u8)(sec2 == 1 ? b.ch + 2 : b.ch - 2); }
    if (five && b.vht && vw && vc) { int d = (int)b.ch - vc; if (d == 2 || d == -2 || d == 6 || d == -6) { b.wide = 2; b.mid = (u8)vc; } }
    w = (int)b.ch - b.mid; b.side = w == 2 ? 1 : w == -2 ? 2 : w == 6 ? 3 : w == -6 ? 4 : 0; if (!b.ht || !five) b.vht = 0; b.slow = !five && !(b.cap & 0x400);
    b.edca[0] = ac(2, 0x32, 47, &b); b.edca[1] = ac(2, 0x43, 94, &b); b.edca[2] = ac(3, 0xA4, 0, &b); b.edca[3] = ac(7, 0xA4, 0, &b);
    if (wm) { b.wmm = 1; for (int i = 0; i < 4; i++) { const u8 *r = wm + i * 4; int k = r[0] >> 5 & 3, to = k == 0 ? 2 : k == 1 ? 3 : k == 2 ? 1 : 0; if (r[0] & 16) b.acm |= (u8)(1 << k); b.edca[to] = ac(r[0] & 15, r[1], (int)LE(r + 2), &b); } } else if (!b.wmm) b.edca[2] = ac(2, b.rates & 0xFF0 ? 0xA4 : 0xA5, 0, &b);
    b.dbm = lvl; b.seen = now_ns(); struct bss *o = 0, *old = all;
    for (int i = 0; i < nall; i++) { if (!memcmp(all[i].id, b.id, 6)) o = &all[i]; if (all[i].seen < old->seen) old = &all[i]; }
    if (state == ON && !memcmp(b.id, at.id, 6)) { heard = b.seen; if (lvl < 1) dbm = (dbm * 7 + lvl) / 8; if (go || b.ch != at.ch) { moved = 1; wq_wake(&wq, 0); } }
    if (o) { if (lvl > 0) b.dbm = o->dbm; else if (b.seen - o->seen < 5 * S) b.dbm = (o->dbm + lvl) / 2; if (!b.sl || !b.ssid[0]) { memcpy(b.ssid, o->ssid, 33); b.sl = o->sl; } } else o = nall < 96 ? &all[nall++] : old;
    *o = b;
}

// ---- saying things
static u8 *mg(int kind, const u8 *to) { u8 *f = g_wl->slot(WQ_MGMT); if (!f) return 0; memset(f, 0, 24); f[0] = (u8)kind; memcpy(f + 4, to, 6); memcpy(f + 10, g_wl->mac, 6); memcpy(f + 16, to, 6); return f; }
static void mgo(u8 *f, u8 *e) { said = now_ns(); g_wl->send(WQ_MGMT, (u32)(e - f), 0, WF_SAFE); }
static u8 *ie(u8 *p, int id, const void *d, u32 n) { *p++ = (u8)id; *p++ = (u8)n; memcpy(p, d, n); return p + n; }
static u8 *rates(u8 *p, int five) { u8 r[12]; int n = 0; for (int i = five ? 4 : 0; i < 12; i++) r[n++] = rt[i] | (five ? i == 4 || i == 6 || i == 8 ? 128 : 0 : i < 4 ? 128 : 0); p = ie(p, 1, r, MIN(n, 8)); return n > 8 ? ie(p, 50, r + 8, (u32)n - 8) : p; }
static void probe(int c) { static const u8 ff[6] = { 255, 255, 255, 255, 255, 255 }; u8 *f = mg(0x40, ff), *p; if (!f) return; p = ie(f + 24, 0, "", 0); mgo(f, rates(p, c > 14)); }
static void null(int sleepy) { u8 *f = mg(0x48, at.id); if (!f) return; f[1] = 1 | (sleepy ? 16 : 0); mgo(f, f + 24); }
static void bye(int reason) { u8 *f = mg(0xC0, at.id); if (!f) return; f[24] = (u8)reason; f[25] = 0; mgo(f, f + 26); }
static void act(const u8 *d, u32 n) { u8 *f = mg(0xD0, at.id); if (!f) return; memcpy(f + 24, d, n); mgo(f, f + 24 + n); }

static int put(const u8 *e, u32 n, int tid, int safe) {      // an Ethernet frame, out over the air
    static const u8 tq[8] = { WQ_BE, WQ_BK, WQ_BK, WQ_BE, WQ_VI, WQ_VI, WQ_VO, WQ_VO }; static const u8 tk4[8] = { 0, 1, 1, 0, 2, 2, 3, 3 }; if (!at.wmm || at.acm >> tk4[tid] & 1) tid = 0; if (n > 1600) return -1;
    int q = tq[tid]; u8 *f = g_wl->slot(q), *p; if (!f) return -1; u32 h = at.wmm ? 26 : 24; int sx = at.wmm ? tid : 8, enc = tk.on;
    f[0] = at.wmm ? 0x88 : 8; f[1] = 1 | (enc ? 0x40 : 0); f[2] = f[3] = 0; memcpy(f + 4, at.id, 6); memcpy(f + 10, g_wl->mac, 6); memcpy(f + 16, e, 6); f[22] = (u8)(sn[sx] << 4); f[23] = (u8)(sn[sx] >> 4); sn[sx] = (sn[sx] + 1) & 4095; if (at.wmm) { f[24] = (u8)tid; f[25] = 0; }
    p = f + h; u64 pn = 0; if (enc) { pn = ++tk.pn; p[0] = (u8)pn; p[1] = (u8)(pn >> 8); p[2] = 0; p[3] = 0x20; p[4] = (u8)(pn >> 16); p[5] = (u8)(pn >> 24); p[6] = (u8)(pn >> 32); p[7] = (u8)(pn >> 40); p += 8; }
    u8 *b = p; memcpy(p, "\xAA\xAA\x03\x00\x00\x00", 6); memcpy(p + 6, e + 12, n - 12); u32 k = n - 6; p += k; if (enc) { ccm(&tk, f, pn, b, k, p, 1); p += 8; }
    int how = safe ? WF_SAFE : 0, g = tid; said = now_ns(); if (!safe && at.wmm && bat[g].on) how |= WF_AGG | bat[g].agg << 8; if (!safe && at.prot && at.ch > 14 && n > 500) how |= WF_RTS; g_wl->send(q, (u32)(p - f), tid, how);
    if (at.wmm && at.mcs && !plain && !g_wl->nobat && !bat[g].on && ++bat[g].n > 16 && bat[g].tries < 4 && said - bat[g].asked > S) { bat[g].tries++; bat[g].asked = said; u8 a[9] = { 3, 0, (u8)(g + 1), (u8)(2 | g << 2), 0x10, 0, 0, (u8)(sn[g] << 4), (u8)(sn[g] >> 4) }; act(a, 9); }
    return 0;
}
static int out(struct netif *b, const void *eth, u16 n) {
    const u8 *e = eth; if (!b->link_up || n < 14 || state != ON) return -1; int tid = e[12] == 8 && !e[13] ? e[15] >> 5 : e[12] == 0x86 && e[13] == 0xDD ? e[14] >> 1 & 7 : 0;
    if (!away) return put(e, n, tid, 0);
    if (nline > 200) return -1; struct wait1 *w = kmalloc(sizeof *w + n), **q = &line; if (!w) return -1; w->next = 0; w->n = n; memcpy(w->b, e, n); while (*q) q = &(*q)->next; *q = w; nline++; return 0;
}
static void hang(int on) { away = on; for (struct wait1 *w; !on && (w = line);) { line = w->next; nline--; if (state == ON) put(w->b, w->n, 0, 0); kfree(w); } }

// ---- hearing things
static void eth(u8 *p, u32 n, const u8 *da, const u8 *sa) {   // p is at the 8 bytes Wi-Fi puts where Ethernet has its header
    if (n < 8 || !memcmp(sa, g_wl->mac, 6)) return; if (memcmp(p, "\xAA\xAA\x03\x00\x00", 5)) return; u8 d[12]; memcpy(d, da, 6); memcpy(d + 6, sa, 6);
    if (p[6] == 0x88 && p[7] == 0x8E) { if (memcmp(d, g_wl->mac, 6) || n - 8 > sizeof eq[0].b || (eqh + 1) % 6 == eqt) return; memcpy(eq[eqh].b, p + 8, n - 8); eq[eqh].n = n - 8; eqh = (eqh + 1) % 6; wq_wake(&wq, 0); return; }
    if (!nif.link_up) return; p -= 6; memcpy(p, d, 12); netif_rx(&nif, p, (u16)(n + 6));
}
static void give(u8 *f, u32 n, int tid, u64 pn) {
    u32 h = (f[0] & 0x80 ? 26u : 24u) + (f[0] & 0x80 && f[1] & 0x80 ? 4 : 0); int qos = f[0] & 0x80, enc = f[1] & 0x40, grp = f[4] & 1;
    if (enc) { struct key *k = grp ? &gk[f[h + 3] >> 6] : &tk; if (pn <= k->rpn[tid]) { nbad++; return; } k->rpn[tid] = pn; h += 8; }
    if (n < h + 8) return; u8 *p = f + h; n -= h;
    if (qos && f[24] & 0x80) { while (n >= 14) { u32 l = g16(p + 12); if (l + 14 > n) break; u8 *nx = p + ((14 + l + 3) & ~3u); if (memcmp(p, "\xAA\xAA\x03\x00\x00\x00", 6)) eth(p + 14, l, p, p + 6); if ((u32)(nx - p) >= n) break; n -= (u32)(nx - p); p = nx; } return; }
    eth(p, n, f + 4, f + 16);
}
static void ba_step(struct ba *b, int tid, int upto) {        // hand over everything up to there, and whatever follows on without a gap
    for (; b->held;) { struct held *h = &b->h[b->head & 63]; if (!h->f && upto <= 0) break; if (h->f) { u8 *f = h->f; h->f = 0; b->held--; give(f, h->n, tid, h->pn); kfree(f); } else nlost++; b->head = (b->head + 1) & 4095; upto--; }
    if (upto > 0) b->head = (u16)((b->head + upto) & 4095); b->since = now_ns();
}
static void ba_end(int tid) { struct ba *b = &bar[tid]; if (b->on) { ba_step(b, tid, 64); if (g_wl->ba) g_wl->ba(tid, 0, 0, 0); } b->on = 0; }
static void act_in(const u8 *f, u32 n) {
    const u8 *a = f + 24; if (n < 27 || a[0] != 3) return;
    if (a[1] == 0 && n >= 33) {
        u32 p = LE(a + 3); int tid = p >> 2 & 15, w = p >> 6 & 1023, no = tid > 7 || plain || !at.ht; if (!w || w > 64) w = 64;
        if (!no) { ba_end(tid); if (g_wl->ba && g_wl->ba(tid, 1, (int)(LE(a + 7) >> 4), w)) no = 1; }
        if (!no) { struct ba *b = &bar[tid]; b->on = 1; b->held = 0; b->head = (u16)(LE(a + 7) >> 4); b->win = (u16)w; }
        u32 q = (p & 0x3F & ~1u) | (p & 1 && at.ht && !g_wl->small ? 1 : 0) | (u32)w << 6; u8 r[9] = { 3, 1, a[2], no ? 37 : 0, 0, (u8)q, (u8)(q >> 8), a[5], a[6] }; act(r, 9);
    } else if (a[1] == 1 && n >= 33) { u32 p = LE(a + 5); int tid = p >> 2 & 15, w = p >> 6 & 1023; if (tid < 8 && !LE(a + 3) && w > 1) { bat[tid].on = 1; bat[tid].agg = (u8)(MIN(w, 64) / 2 - 1); if (!bat[tid].agg) bat[tid].agg = 1; } else if (tid < 8) bat[tid].tries = 4; }
    else if (a[1] == 2 && n >= 30) { u32 p = LE(a + 2); int tid = p >> 12 & 15; if (tid < 8) { if (p >> 11 & 1) ba_end(tid); else bat[tid].on = 0; } }
}
void wl_acked(void) { if (state >= JOINING) heard = now_ns(); }
void wl_rx(const u8 *cf, u32 n, int lvl, int rate) {
    u8 *f = (u8 *)cf; (void)rate; nrx++; if (n < 24 || f[0] & 3) return; int ours = !memcmp(f + 4, g_wl->mac, 6), theirs = state >= JOINING && !memcmp(f + 10, at.id, 6), kind = f[0] & 0xFC;
    if (kind == 0x80 || kind == 0x50) { beacon(f, n, lvl); return; }
    if (!theirs || (!ours && !(f[4] & 1))) return; heard = now_ns(); if (lvl < 1 && ours) dbm = (dbm * 7 + lvl) / 8;
    switch (kind) {
    case 0xB0: if (ours && n >= 30 && LE(f + 26) == 2) { authst = (int)LE(f + 28); wq_wake(&wq, 0); } return;
    case 0x10: if (ours && n >= 30) { aid = (u16)(LE(f + 28) & 0x3FFF); assst = (int)LE(f + 26); wq_wake(&wq, 0); } return;
    case 0xC0: case 0xA0: if (n >= 26 && state >= JOINING) { kicked = (int)LE(f + 24) | 0x10000; kprintf("[wifi] shown the door, reason %u\n", LE(f + 24)); wq_wake(&wq, 0); } return;
    case 0xD0: if (state == ON && ours) act_in(f, n); return;
    }
    if ((f[0] & 0x0C) != 8 || f[0] & 0x40 || (f[1] & 3) != 2) return;
    int qos = f[0] & 0x80, tid = qos ? f[24] & 15 : 16, grp = f[4] & 1; u16 sq = (u16)LE(f + 22); u32 h = (qos ? 26 : 24) + (qos && f[1] & 0x80 ? 4 : 0); if (n < h + 8 || sq & 15 || f[1] & 4) return;   // nobody cuts packets up any more
    if (!grp) { if (f[1] & 8 && last[tid] == sq + 1) return; last[tid] = (u16)(sq + 1); }
    u64 pn = 0;
    if (f[1] & 0x40) {
        u8 *c = f + h, mic[8]; struct key *k = grp ? &gk[c[3] >> 6] : &tk; if (!k->on || !(c[3] & 32) || n < h + 24) return; pn = c[0] | (u64)c[1] << 8 | (u64)c[4] << 16 | (u64)c[5] << 24 | (u64)c[6] << 32 | (u64)c[7] << 40;
        n -= 8; memcpy(mic, f + n, 8); u8 m2[8]; ccm(k, f, pn, c + 8, n - h - 8, m2, 0); if (memcmp(mic, m2, 8)) { nbad++; return; }
    } else if (at.sec && !(memcmp(f + h, "\xAA\xAA\x03\x00\x00\x00\x88\x8E", 8) == 0)) return;       // in the clear, on a network with a password
    struct ba *b = qos && !grp && tid < 8 && bar[tid].on ? &bar[tid] : 0; if (!b) { give(f, n, tid, pn); return; }
    sq >>= 4; int d = (sq - b->head) & 4095; if (d >= 2048) return;                                   // had that one, or gave up on it
    if (d >= b->win) { ba_step(b, tid, d - b->win + 1); d = (sq - b->head) & 4095; }
    if (!d) { b->head = (b->head + 1) & 4095; give(f, n, tid, pn); ba_step(b, tid, 0); return; }
    struct held *s = &b->h[sq & 63]; if (s->f) return; s->f = kmalloc(n + 8); if (!s->f) return; memcpy(s->f, f, n); s->n = n; s->pn = pn; if (!b->held++) b->since = now_ns();
}
static void poll(struct netif *b) {
    (void)b; if (!up) return; g_wl->poll(); u64 t = now_ns();
    for (int i = 0; i < 8; i++) if (bar[i].on && bar[i].held && t - bar[i].since > 60000000) { int k = 0; while (k < 64 && !bar[i].h[(bar[i].head + k) & 63].f) k++; ba_step(&bar[i], i, k); }
}

// ---- the handshake: proving to each other that we know the password without ever saying it
static void eapol(int info, const u8 *data, u32 dn, const u8 *nonce) {
    u8 b[14 + 4 + 95 + 64] = { 0 }, *k = b + 14; memcpy(b, at.id, 6); memcpy(b + 6, g_wl->mac, 6); b[12] = 0x88; b[13] = 0x8E; k[0] = 1; k[1] = 3; p16(k + 2, (u16)(95 + dn)); k[4] = 2; p16(k + 5, (u16)(info | KI_MIC)); memcpy(k + 9, replay, 8); if (nonce) memcpy(k + 17, nonce, 32); p16(k + 97, (u16)dn); if (dn) memcpy(k + 99, data, dn);
    u8 m[16]; wpa_eapol_mic(ptk, info & 7, k, 99 + dn, m); memcpy(k + 81, m, 16); put(b, 14 + 99 + dn, 7, 1);
}
static const u8 my_rsn[22] = { 48, 20, 1, 0, 0, 0x0F, 0xAC, 4, 1, 0, 0, 0x0F, 0xAC, 4, 1, 0, 0, 0x0F, 0xAC, 2, 0, 0 };
static int gtk(const u8 *d, u32 n, u64 rsc) {   // the same key twice keeps its count, or old packets would be welcome again
    for (u32 i = 0; i + 2 <= n && i + 2 + d[i + 1] <= n && d[i] != 0; i += 2u + d[i + 1]) if (d[i] == 221 && d[i + 1] >= 22 && !memcmp(d + i + 2, "\x00\x0F\xAC\x01", 4)) { int ix = d[i + 6] & 3; if (d[i + 1] != 22) return 0; struct key *k = &gk[ix]; if (k->on && !memcmp(k->rk, d + i + 8, 16)) return ix + 1; key_set(k, d + i + 8); for (int z = 0; z < 17; z++) k->rpn[z] = rsc; return ix + 1; } return 0; }
static int hello(void) {                     // one letter from them. 1: we're in, 2: new group key, 0: nothing much
    if (eqh == eqt) return 0; u8 *k = eq[eqt].b; u32 n = eq[eqt].n; eqt = (eqt + 1) % 6; if (n < 99 || k[1] != 3 || k[4] != 2) return 0; u32 want = 4u + g16(k + 2), dn = g16(k + 97); if (want < 99 || want > n || dn + 99 > want) return 0; n = want;
    int i = g16(k + 5), v = i & 7; if (!(i & KI_ACK)) return 0; if (g4 && memcmp(k + 9, replay, 8) <= 0) return 0;
    if (i & KI_PAIRWISE && !(i & KI_MIC)) { if (state != JOINING) return 0; memcpy(replay, k + 9, 8); krand_bytes(snonce, 32); wpa_ptk(me->pmk, at.id, g_wl->mac, k + 17, snonce, ptk); if (!m1s++) kprintf("[wifi] handshake: they asked, we answered\n"); eapol(v | KI_PAIRWISE, my_rsn, 22, snonce); g4 = 1; return 0; }
    if (!g4 || !wpa_eapol_mic_ok(ptk, v, k, n)) { nbad++; return 0; }
    u8 t[600]; if (i & KI_ENCRYPTED) { if (dn < 24 || dn & 7 || aes_key_unwrap(ptk + 16, k + 99, dn, t)) { nbad++; return 0; } dn -= 8; } else memcpy(t, k + 99, dn);
    memcpy(replay, k + 9, 8); u64 rsc = 0; for (int j = 0; j < 6; j++) rsc |= (u64)k[65 + j] << j * 8; if (!gtk(t, dn, rsc)) return 0;
    if (i & KI_PAIRWISE) { eapol(v | KI_PAIRWISE | KI_SECURE, 0, 0, 0); if (!tk.on) { key_set(&tk, ptk + 32); kprintf("[wifi] handshake: got the keys\n"); } return 1; }
    eapol(v | KI_SECURE, 0, 0, 0); return 2;
}
static void stretch(struct known *k) {        // the password, made expensive to guess
    if (k->ready) return; u32 pl = (u32)strlen(k->pass);
    if (pl == 64) { for (int i = 0; i < 32; i++) { int v = 0; for (int j = 0; j < 2; j++) { int c = k->pass[i * 2 + j] | 32; v = v << 4 | (c > 96 ? c - 87 : c & 15); } k->pmk[i] = (u8)v; } k->ready = 1; return; }
    for (int b = 0; b < 2; b++) { u8 u[36], t[20], o[20]; memcpy(u, k->ssid, k->sl); p32(u + k->sl, (u32)b + 1); hmac_sha1((u8 *)k->pass, pl, u, k->sl + 4u, t); memcpy(o, t, 20); for (int i = 1; i < 4096; i++) { hmac_sha1((u8 *)k->pass, pl, t, 20, t); for (int j = 0; j < 20; j++) o[j] ^= t[j]; if (!(i & 255)) nap(1); } memcpy(k->pmk + b * 20, o, b ? 12 : 20); }
    k->ready = 1;
}

// ---- getting in
static void forget_link(void) {
    for (int i = 0; i < 8; i++) { for (int j = 0; j < 64; j++) if (bar[i].h[j].f) { kfree(bar[i].h[j].f); bar[i].h[j].f = 0; } bar[i].on = bar[i].held = 0; } memset(bat, 0, sizeof bat); memset(&tk, 0, sizeof tk); memset(gk, 0, sizeof gk); memset(ptk, 0, 48); memset(last, 0, sizeof last); memset(sn, 0, sizeof sn); memset(replay, 0, 8); g4 = 0; eqh = eqt = 0;
}
extern int g_wlhold;
static void drop(int say) {
    if (state >= JOINING && say && !g_wl->bad) { hang(0); bye(3); nap(20); } nif.link_up = 0; if (state >= JOINING && !g_wl->bad) g_wl->join(0); state = NONE; hang(0); forget_link(); kicked = moved = 0; net_kick();
}
// For whoever reads the log later: how the card's doing, on one line. No names, no addresses, anywhere in here
static void diary(const char *when) {
    static int pages; static u64 penned; if (pages++ > 12 && now_ns() - penned < 60 * S) return; penned = now_ns();     // the log has to last
    char *b = kmalloc(2048); if (!b) return; int n = snprintf(b, 2048, "frames=%d lost=%d bad=%d ", nrx, nlost, nbad); if (g_wl->tell) n += g_wl->tell(b + n, 2047 - n);
    for (int i = 0; i < n && b[i]; i++) if (b[i] == '\n') b[i] = ' '; kprintf("[wifi] %s: %s\n", when, b); kfree(b);
}
static int ago(u64 t) { return (int)((now_ns() - t) / 1000000); }
static int join(const struct bss *b, struct known *k) {
    u64 t0 = now_ns();
    at = *b; me = k; state = JOINING; why = ""; forget_link(); kicked = 0; dbm = b->dbm; int five = at.ch > 14, slow = plain || k->fails % 3 == 2; if (slow || at.sec > 1) { at.wide = 0; at.mid = at.ch; at.side = 0; at.ht = at.vht = 0; at.mcs = 0; } if (g_wl->wide < 2) { at.vht = 0; if (at.wide == 2) { at.wide = 1; at.mid = (u8)(at.mid + (at.ch > at.mid ? 4 : -4)); at.side = at.ch > at.mid ? 1 : 2; } if (at.wide && !at.h40) { at.wide = 0; at.mid = at.ch; at.side = 0; } } if (!at.vht && at.wide == 2) { at.wide = 0; at.mid = at.ch; at.side = 0; } if (!at.vht) at.vmcs = 0;
    kprintf("[wifi] joining %s network on channel %d (middle %d), %d MHz, %d dBm, rates %x ht %x vht %x wmm %d%s\n", at.sec ? "a wpa2" : "an open", at.ch, at.mid, 20 << at.wide, at.dbm, at.rates, at.mcs, at.vmcs, at.wmm, slow ? ", keeping it simple" : "");
    if (at.sec == SEC_WPA2) stretch(k); int r = g_wl->chan(at.mid, at.wide, at.side, 0); if (!r) g_wl->tune();
    struct wlpeer p = { .ch = at.mid, .wide = at.wide, .side = at.side, .slow = at.slow, .rates = at.rates ? at.rates : five ? 0xFF0 : 0xF, .mcs = at.vht ? 0 : at.mcs & (g_wl->streams > 1 ? 0xFFFF : 0xFF), .vht = at.vht ? at.vmcs : 0, .density = MAX(at.dens, 4), .prot = at.prot, .amp = at.amp }; memcpy(p.mac, at.id, 6); memcpy(p.edca, at.edca, 16); p.sgi = at.wide == 2 ? at.sgi >> 2 & 1 : at.wide ? at.sgi >> 1 & 1 : at.sgi & 1;
    g_wl->aim(&p); authst = -1; m1s = 0;
    for (int i = 0; i < 5 && authst < 0 && !kicked; i++) { u8 *f = mg(0xB0, at.id); if (f) { memset(f + 24, 0, 6); f[26] = 1; mgo(f, f + 30); } until(&authst, i ? 300 : 150); }
    if (authst) { why = authst < 0 ? "silent" : "refused"; kprintf("[wifi] %s (%d)\n", authst < 0 ? "no answer to our hello" : "it won't have us", authst); diary("no hello"); drop(0); return -1; }
    kprintf("[wifi] it said hello after %d ms\n", ago(t0));
    assst = -1; kicked = 0;
    for (int i = 0; i < 4 && assst < 0 && !kicked; i++) {
        u8 *f = mg(0, at.id), *q; if (!f) { nap(20); continue; } u32 cap = 1 | (at.sec ? 16 : 0) | (five ? 0 : 0x20) | (at.slow ? 0 : 0x400); f[24] = (u8)cap; f[25] = (u8)(cap >> 8); f[26] = 5; f[27] = 0; q = ie(f + 28, 0, at.ssid, at.sl); q = rates(q, five); if (at.sec) { memcpy(q, my_rsn, 22); q += 22; }
        if (at.ht) { u8 h[26] = { 0 }; u32 c = 0x0C | 0x20 | (g_wl->small ? 0 : 0x800) | (five ? 0x42 : 0); h[0] = (u8)c; h[1] = (u8)(c >> 8); h[2] = 3 | 4 << 2; h[3] = 0xFF; if (g_wl->streams > 1) h[4] = 0xFF; q = ie(q, 45, h, 26); }
        if (at.vht) { u8 v[12] = { 0 }; u32 c = (g_wl->small ? 0 : 2) | 0x20 | 7u << 23; memcpy(v, &c, 4); v[4] = 0xFE; v[5] = 0xFF; v[8] = 0xFE; v[9] = 0xFF; q = ie(q, 191, v, 12); }
        if (at.wmm) q = ie(q, 221, "\x00\x50\xF2\x02\x00\x01\x00", 7);
        mgo(f, q); until(&assst, 400);
    }
    if (assst) { why = assst < 0 ? "silent" : "refused"; kprintf("[wifi] %s (%d)\n", assst < 0 ? "no answer to our request" : "it turned us down", assst); diary("not let in"); drop(0); return -1; }
    kprintf("[wifi] let in as number %d after %d ms\n", aid, ago(t0));
    p.aid = aid; g_wl->join(&p); heard = now_ns();
    if (at.sec) { u64 end = now_ns() + 6 * S; int in = 0; while (!in && m1s < 4 && now_ns() < end && !kicked && !g_wl->bad) { if (eqh == eqt) sleep_on(&wq, now_ns() + 200000000); in = hello() == 1; }
        if (!in) { int asked = g4; why = asked ? "password" : "silent"; kprintf("[wifi] %s\n", asked ? "it didn't like the password" : "no handshake"); diary("no keys"); if (asked && ++k->bad > 1) k->later = ~0ull; drop(1); return -1; } }
    state = ON; since = heard = now_ns(); k->fails = k->bad = 0; k->later = 0; nif.link_up = 1; net_kick(); wrote = 0; kprintf("[wifi] connected after %d ms\n", ago(t0)); return 0;
}

// ---- listening around. On a channel where radar has the last word we only listen, everywhere else we ask
static struct known *known(const struct bss *b) { for (int i = 0; i < nkn; i++) if (kn[i].sl == b->sl && !memcmp(kn[i].ssid, b->ssid, 32)) return &kn[i]; return 0; }
static int near(void) { u64 t = now_ns(); for (int i = 0; i < nall; i++) { struct known *k = known(&all[i]); if (k && t > k->later && t - all[i].seen < 5 * S && all[i].dbm > -70 && all[i].ch > 14) return 1; } return 0; }
static void look(void) {
    static const u8 chs[] = { 1, 6, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13, 36, 40, 44, 48, 149, 153, 157, 161, 165, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144 }; int was = state, had = nrx; if (state != ON) state = FINDING;
    if (g_wl->hunt) { static int turn; const struct known *k = was != ON && !asked && nkn && !(turn++ & 1) ? me ? me : &kn[0] : 0; g_wl->hunt(k ? k->ssid : 0, k ? k->sl : 0, was == ON); }     // first straight to the one we know, then everybody
    else for (u32 i = 0; i < sizeof chs && !g_wl->bad && !kicked && !off; i++) {
        if (i == 22 && was != ON && !asked && near()) break;                  // home is in sight, the rest can wait
        int c = chs[i], ask = c < 12 || (c > 14 && c < 52) || c > 144; if (c > 14 && g_wl->two) continue; if (was == ON) { null(1); nap(4); hang(1); } g_wl->scan(1); if (g_wl->chan(c, 0, 0, 1)) break; if (ask) { nap(2); probe(c); } nap(ask ? 28 : 110); if (ask) { probe(c); nap(30); }
        if (was == ON) { g_wl->chan(at.mid, at.wide, at.side, 1); g_wl->scan(0); hang(0); null(0); nap(80); }
    }
    if (was != ON) { if (!g_wl->hunt) g_wl->scan(0); state = NONE; } u64 t = now_ns(); int k = 0; for (int i = 0; i < nall; i++) if (t - all[i].seen < 40 * S) all[k++] = all[i]; nall = k; scanned = t;
    static int told; if (was == ON) return; static int before = -1; if (told < 10 || nall != before) kprintf("[wifi] %d networks, %d frames heard\n", nall, nrx - had); before = nall; if (!nrx) diary("silence"); if (told++ > 3 || !nall) return;
    char l[400]; int z = 0; for (int i = 0; i < nall && z < 370; i++) z += snprintf(l + z, 400u - (u64)z, " %d/%d/%d%s", all[i].ch, all[i].dbm, 20 << all[i].wide, all[i].sec == SEC_OPEN ? "" : all[i].sec == SEC_WPA2 ? "/wpa2" : all[i].sec == SEC_WPA3 ? "/wpa3" : all[i].sec == SEC_WORK ? "/work" : "/old"); kprintf("[wifi] channel/dBm/MHz:%s\n", l);
}
static int same(const struct known *a, const struct known *b) { return a->sl == b->sl && !memcmp(a->ssid, b->ssid, 32); }
static void read_known(void) { }              // BoltMedic has no disk: it knows what it was told since it started
static void take(void) {      // a fresh request: to the front, and forgiven for whatever happened before
    read_known(); struct known *k = 0; for (int i = 0; i < nkn; i++) if (same(&kn[i], &fresh)) k = &kn[i]; if (!k) { if (nkn > 47) nkn--; k = &kn[nkn++]; *k = fresh; } else if (strcmp(k->pass, fresh.pass)) { u8 fl = k->file; *k = fresh; k->file = fl; } k->later = 0; k->bad = 0; k->fails = 0; memset(fresh.pass, 0, 65);
}
static int nice(const struct bss *b) { return MIN(b->dbm, -45) + (b->ch > 14 ? 10 : 0); }
static int pick(void) {
    struct bss *best = 0; u64 t = now_ns(); int seen = 0;
    for (int i = 0; i < nall; i++) { struct bss *b = &all[i]; struct known *k = known(b); if (!k || t - b->seen > 25 * S) continue; if (onlyl && (onlyl != b->sl || memcmp(only, b->ssid, 32))) continue; seen++; const char *no = b->sec == SEC_WPA3 ? "wpa3" : b->sec == SEC_WORK ? "work" : b->sec > SEC_WPA2 ? "old" : !b->sec == !k->pass[0] ? 0 : b->sec ? "password" : "open"; if (no) { if (onlyl) why = no; continue; } if (!onlyl && t < k->later) continue; if (!best || nice(b) > nice(best)) best = b; }
    if (!best) { if (onlyl && !seen) why = "gone"; return 0; } struct bss b = *best; struct known *k = known(&b); if (!join(&b, k)) { onlyl = 0; return 1; }
    if (k->later != ~0ull) k->later = now_ns() + MIN(1u << MIN(k->fails, 6), 60u) * S; k->fails++; return -1;
}
static void poller(void *a) { (void)a; for (;;) { if (up && (state || away)) net_kick(); nap(up && state ? 3 : 200); } }

// ---- the one that runs it all
static struct wl *spare(void) { struct wl *w = rtwusb_find(); return w && w != g_wl && !w->away ? w : 0; }
static void run(void *a) {
    struct wl *home = 0;            // the built-in card, when it gave up and a stick took over
    int tries = 0, polling = 0; (void)a; read_known(); strlcpy(nif.name, "wlan0", 8); nif.send = out; nif.poll = poll;
    for (;;) {
        if (reread) { reread = 0; read_known(); if (state == NONE && nkn && now_ns() - scanned > 20 * S) askscan = 1; } if (asked) { asked = 0; take(); if (now_ns() - scanned > 20 * S) askscan = 1; }
        if (g_wl->away) { if (up) { g_wlhold = 0; drop(0); up = 0; g_wl->stop(); } state = NONE; nall = 0; why = ""; tries = 0; askscan = 0; if (off > 1) off = 0; if (home) { g_wl = home; home = 0; } else if (g_wl->away) sleep_on(&wq, now_ns() + 60 * S); continue; }
        if (off == 2 && !up && spare()) { kprintf("[wifi] trying the stick instead\n"); home = g_wl; g_wl = spare(); off = 0; tries = 0; nall = 0; why = ""; g_wl->bad = 0; continue; }
        if (off || g_wl->bad) { if (up) { g_wlhold = !off; drop(!g_wl->bad); up = 0; g_wl->stop(); if (off) kprintf("[wifi] off\n"); else { why = "stuck"; static int falls; static u64 fell; if (now_ns() - fell > 600 * S) falls = 0; if (!falls++) fell = now_ns(); if (falls >= 6) { kprintf("[wifi] it keeps falling over. Turn Wi-Fi off and on to try again\n"); falls = 0; off = 2; } else nap(500); } } g_wl->bad = 0; if (off) { tries = 0; state = NONE; if (off != 2 || !spare()) sleep_on(&wq, now_ns() + 60 * S); continue; } }
        if (!up) {
            if (g_wl->start()) { why = "stuck"; tries++; state = NONE; if (tries >= 4) { kprintf("[wifi] giving up on the card. Turn Wi-Fi off and on to try again\n"); off = 2; } else nap(1500); continue; }
            static int once; tries = 0; up = 1; why = ""; memcpy(nif.mac, g_wl->mac, 6); if (!once) { once = 1; netif_register(&nif); } askscan = 1;
        }
        if (!polling && (g_wl->mute || (nrx > 5 && !g_wlirq))) { polling = 1; if (!g_wl->mute) kprintf("[wifi] interrupts aren't getting through, looking often instead\n"); task_new_kernel(poller, 0, "wifi-poll"); }
        if (state == NONE) {
            if (askscan) { askscan = 0; read_known(); look(); }
            int r = pick(), nth = 0; while (r < 0 && nth++ < (onlyl ? 2 : 0) && !g_wl->bad && !off) r = pick(); if (r > 0 || g_wl->bad || off) continue; for (int i = 0; onlyl && i < nkn; i++) if (!kn[i].file && kn[i].sl == onlyl && !memcmp(kn[i].ssid, only, 32)) kn[i--] = kn[--nkn]; onlyl = 0;      // asked for, didn't work, never written down
            u64 t = now_ns(), w = t + (nkn ? 15 : 86400) * S; for (int i = 0; i < nkn; i++) if (kn[i].later > t && kn[i].later < w) w = kn[i].later; if (!askscan && !reread && !asked) { sleep_on(&wq, w); if (now_ns() >= w) askscan = 1; } continue;
        }
        static u64 ticked; u64 t = now_ns(); if (eqh == eqt && !kicked && !moved && !leave && !askscan && !onlyl && !reread) sleep_on(&wq, t + S / 2); t = now_ns();
        while (eqh != eqt) if (hello() == 2) kprintf("[wifi] new group key\n");
        if (leave || kicked || moved || (t > heard && t - heard > 8 * S)) { int bye2 = leave; if (!leave && !kicked) kprintf("[wifi] lost it, %s\n", moved ? "it moved to another channel" : "nothing heard for 8 seconds"); if (leave != 1) diary("before that"); if (leave == 1) { why = ""; read_known(); if (me && !me->file) { *me = kn[--nkn]; me = 0; } } else why = "lost"; g_wlhold = !leave; leave = 0; drop(bye2); askscan = 1; continue; }
        if (onlyl) { if (onlyl == at.sl && !memcmp(only, at.ssid, 32)) onlyl = 0; else { g_wlhold = 0; drop(1); askscan = 1; continue; } }
        if (t > heard && t - heard > 3 * S && t - said > S) null(0); else if (t - said > 20 * S) null(0);
        if (t - ticked > 2 * S) { ticked = t; g_wl->tick(dbm); if (!g_wl->bad && g_wl->warm && g_wl->warm()) { hang(1); g_wl->tune(); hang(0); } }
        if (wrote < 2 && ago(since) > (wrote ? 60000 : 10000)) diary(wrote++ ? "after a minute" : "after ten seconds");
        if (askscan) { askscan = 0; look(); }
    }
}
static int went;
void wifi_go(void) { extern struct wl *wlsim_find(void) __attribute__((weak)); extern char g_cmdline[]; if (strstr(g_cmdline, "nowifi")) { kprintf("[wifi] staying out of it, as told\n"); return; } if (wlsim_find && strstr(g_cmdline, "wifisim")) g_wl = wlsim_find(); if (!g_wl) g_wl = rtw_find(); if (!g_wl) g_wl = iwl_find(); if (!g_wl) g_wl = ath_find(); if (!g_wl) g_wl = athold_find(); if (!g_wl) g_wl = rtwusb_find(); if (g_wl) task_new_kernel(run, 0, "wifi"); went = 1; }
void wifi_new(struct wl *w) {
    if (!went) return; if (!g_wl) { g_wl = w; task_new_kernel(run, 0, "wifi"); } else { if (g_wl != w && !w->away && off != 2) kprintf("[wifi] there's a card already, so the stick can rest\n"); wq_wake(&wq, 0); }
}

// ---- for BoltMedic's wifi command
#include "wifiask.h"
int wifi_state(struct wifi_now *o) {
    memset(o, 0, sizeof *o); if (!g_wl || g_wl->away) return 0;
    o->chip = g_wl->chip; o->why = why; o->state = off ? W_OFF : !up ? W_LOOKING : state == NONE ? scanned ? W_NONE : W_LOOKING : state == FINDING ? W_LOOKING : state == JOINING ? W_JOINING : W_ON;
    if (state >= JOINING) { memcpy(o->name, at.ssid, 32); o->dbm = dbm; o->ch = at.ch; } o->busy = onlyl != 0; o->scans = scanned; return 1;
}
// Strongest first, one line per name
int wifi_seen(struct wifi_net *o, int max) {
    static u8 done[96]; memset(done, 0, sizeof done); int n = 0;
    while (n < max) {
        struct bss *x = 0; for (int i = 0; i < nall; i++) if (!done[i] && all[i].ssid[0] && (!x || all[i].dbm > x->dbm)) x = &all[i];
        if (!x) break; memset(&o[n], 0, sizeof o[n]); memcpy(o[n].name, x->ssid, 32); o[n].len = x->sl; o[n].dbm = x->dbm; o[n].kind = x->sec == SEC_OPEN ? N_OPEN : x->sec == SEC_WPA2 ? N_WPA2 : N_NO;
        for (int i = 0; i < nall; i++) if (all[i].sl == x->sl && !memcmp(all[i].ssid, x->ssid, 32)) { if (all[i].sec == SEC_WPA2 && o[n].kind == N_NO) o[n].kind = N_WPA2; done[i] = 1; } n++;
    }
    return n;
}
int wifi_join(const char *name, int len, const char *key) {
    u64 n = strlen(key); if (len < 1 || len > 32 || (n && (n < 8 || n > 64))) return -1;
    memset(&fresh, 0, sizeof fresh); memcpy(fresh.ssid, name, (u64)len); fresh.sl = (u8)len; memcpy(fresh.pass, key, n); memset(only, 0, 33); memcpy(only, name, (u64)len); onlyl = len; off = 0; why = ""; asked = 1; if (state == JOINING) kicked = 1; wq_wake(&wq, 0); return 0;
}
void wifi_scan(void) { askscan = 1; wq_wake(&wq, 0); }
void wifi_leave(void) { leave = 1; if (me) me->later = ~0ull; wq_wake(&wq, 0); }
void wifi_power(int on) { off = !on; if (on) for (int i = 0; i < nkn; i++) if (!kn[i].bad) kn[i].later = 0; wq_wake(&wq, 0); }
