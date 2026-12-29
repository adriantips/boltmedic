// What every Atheros card does the same way, old or new: its registers, five queues to send from, picking speeds and packing bundles.
// ath.c has the AR9300 family and athold.c the ones before it. Each of them includes this and gets a copy of its own.
#pragma once
#include "wl.h"
#include "hw.h"
#include "dma.h"
#include "mmio.h"
#include "driver.h"
#include "timeout.h"
#include "net.h"
int pci_list(struct pci_dev *o, int n);
#define B(n) (1u << (n))
static struct wl me; static struct pci_dev pd; static volatile void *R; static char where[40], chip[40];
static int rev, live, irqs, txc, rxc, five, ch, wide, side, looking, slowslot, home; static u32 wa; static struct wlpeer who;
static int radio(void), again(int cold); static void push(int k), ints(int on), rx_on(void), deaf(void), sleep(void), ears(void), quiet(int fresh);     // what each of them has to bring along

// ---- registers. A card that's gone reads as all ones
static int gone, ones;
static u32 r32(u32 a) { if (gone) return ~0u; u32 v = mmio_read32(R, a); if (v != ~0u) ones = 0; else if (++ones > 5) { ones = 0; if (mmio_read32(R, 0x4020) == ~0u) gone = me.bad = 1; } return v; }
static void w32(u32 a, u32 v) { if (!gone) mmio_write32(R, a, v); }
static void on32(u32 a, u32 b) { w32(a, r32(a) | b); } static void off32(u32 a, u32 b) { w32(a, r32(a) & ~b); }
static void m32(u32 a, u32 m, int v) { w32(a, (r32(a) & ~m) | ((u32)v << __builtin_ctz(m) & m)); }
static void nap(int ms) { sleep_on(0, now_ns() + (u64)ms * 1000000); }
static int bits(u32 a, u32 m, u32 v, int us) { u64 end = now_ns() + (u64)us * 1000, t = now_ns(); for (;;) { if ((r32(a) & m) == v) return 1; if (gone || now_ns() > end) return 0; if (now_ns() - t > 300000) nap(1); else delay_us(5); } }
static int stuck(const char *what) { strlcpy(where, what, 40); kprintf("[wifi] stuck at: %s (rtc=%x agc=%x)\n", what, r32(0x7044), r32(AGC)); return -EIO; }
static void load(const u32 *t, int col) { if (!t) return; u32 w = t[0], n = t[1]; for (t += 2; n--; t += w) { w32(t[0], t[w == 2 ? 1 : w == 3 && col > 2 ? col - 2 : col]); if (t[0] >> 12 == 0x16 || t[0] >> 8 == 0x78) delay_us(100); } }
static int fine(const u8 *m) { return !(m[0] & 1) && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]); }

// ---- in between two things they measured
static int near(int x, const int *px, const int *py, int n) {
    int l = -1, h = -1; for (int i = 0; i < n; i++) { if (px[i] >= x && (h < 0 || px[i] < px[h])) h = i; if (px[i] <= x && (l < 0 || px[i] > px[l])) l = i; }
    if (l < 0) return h < 0 ? 0 : py[h]; if (h < 0 || px[h] == px[l]) return py[l]; int b = 2 * (py[h] - py[l]) * (x - px[l]) / (px[h] - px[l]); return py[l] + b / 2 + b % 2;
}
static int mhz(u8 b) { return five ? 4800 + 5 * b : 2300 + b; }
static int mid(void) { return ch > 14 ? 5000 + 5 * ch : ch == 14 ? 2484 : 2407 + 5 * ch; }
static int main20(void) { return mid() + (side == 1 ? 10 : side == 2 ? -10 : 0); }      // side 1: the main half is the upper one
static void slope(u32 a, u32 b) {
    u32 co = (100u << 24) / (u32)mid(); for (int i = 0; i < 2; i++, co = (u32)((u64)co * 9 / 10)) { int e = 14 - (31 - __builtin_clz(co) - 24); u32 m = (co + B(24 - e - 1)) >> (24 - e); e -= 16; if (!i) { m32(a, 0xFFFE0000, (int)m); m32(a, 0x1E000, e); } else { m32(b, 0x7FFF0, (int)m); m32(b, 15, e); } }
}

// ---- the queues, five of them
#define NF 128
struct fr { u16 n, seq; u8 st, tries, tid, how, h, win; };      // st: free, waiting, in the air, done
struct job { u8 i[32]; u8 n, agg, r[4], t[4], last; u16 bytes; u64 at; };
static struct lane { struct dma_buf b, d; struct fr f[NF + 1]; u32 head, tail; struct job j[2]; int nj, at; u16 bar; u8 bartid, barred; } q[5];
static u32 nsent, nfail, nodd, nheard, nbent, nbunch, nbunched; static int deep = 63;
static void filter(void) { w32(0x803C, 7 | (home && !looking ? 0x200 : 0x10) | 0x1400 | MORE_EARS); w32(0x810C, 0); off32(0x34, 0x10); w32(0x8040, ~0u); w32(0x8044, ~0u); }
static void turns(void) {        // who goes first
    static const u8 e[] = { 3, 2, 1, 0, 0 }; int sl = who.slow ? 20 : 9, si = who.ch > 14 ? 16 : 10; for (u32 i = 0; i < 5; i++) {
        u32 lo = 15, hi = 1023, a = 2, tx = 0; if (home) { u32 v = who.edca[e[i]]; int t = ((int)(v & 255) - si) / sl; lo = B(v >> 8 & 15) - 1; hi = B(v >> 12 & 15) - 1; a = (u32)MAX(t, 1); tx = i < 4 ? (v >> 16) * 32 : 0; }
        w32(0x1040 + i * 4, lo | hi << 10 | a << 20); w32(0x1080 + i * 4, 32 << 8 | 32 << 14 | 10); w32(0x1000 + i * 4, B(i)); w32(0x10C0 + i * 4, tx ? tx | B(20) : 0); w32(0x9C0 + i * 4, 0x800); w32(0x1100 + i * 4, 0x1102);
    } w32(0xA4, 0x1F); w32(0xA8, 0x1F); w32(0xAC, 0x1F | B(23));
}
static void lanes_off(int all) { for (int i = 0; i < 5; i++) { struct lane *l = &q[i]; if (l->f[NF].st) { l->f[NF].st = 0; if (!all) l->barred = 1; } for (u32 k = l->tail; k != l->head; k++) { struct fr *f = &l->f[k % NF]; if (all || (i == WQ_MGMT && f->st == 2)) f->st = 3; else if (f->st == 2) f->st = 1; } l->nj = 0; if (all) { l->tail = l->head; l->barred = 0; } while (l->tail != l->head && l->f[l->tail % NF].st == 3) l->tail++; } }
static void name(int aid) { const u8 *m = who.mac; w32(0x8008, (u32)(m[0] | m[1] << 8 | m[2] << 16) | (u32)m[3] << 24); w32(0x800C, (u32)(m[4] | m[5] << 8) | (u32)aid << 16); }

// ---- speeds. Tries what should be fastest, keeps score, and has another go at the others now and then
static struct { u8 r[32], p[32]; int n, best, second, sure, turn; } rc; static int lastr;
static int fast(int r) { static const u16 lg[] = { 10, 20, 55, 110, 60, 90, 120, 180, 240, 360, 480, 540 }, m20[] = { 65, 130, 195, 260, 390, 520, 585, 650 }; if (r < R_HT) return lg[r]; int v = m20[(r - R_HT) & 7] * ((r - R_HT) / 8 + 1); if (wide) v = v * 27 / 13; return who.sgi ? v * 10 / 9 : v; }     // in 100 kbit
static int airtime(int r, int n) {
    if (r < 4) return 192 + n * 80 / fast(r); if (r < R_HT) { int b = fast(r) * 4 / 10; return 20 + 4 * ((22 + 8 * n + b - 1) / b); } static const u16 b20[] = { 26, 52, 78, 104, 156, 208, 234, 260 }, b40[] = { 54, 108, 162, 216, 324, 432, 486, 540 }; int s = (r - R_HT) / 8 + 1, b = (wide ? b40 : b20)[(r - R_HT) & 7] * s, y = (22 + 8 * n + b - 1) / b; return 32 + 4 * s + (who.sgi ? (y * 18 + 4) / 5 : y * 4);
}
static const u8 old[] = { 0x1B, 0x1A, 0x19, 0x18, 0x0B, 0x0F, 0x0A, 0x0E, 0x09, 0x0D, 0x08, 0x0C };
static u32 code(int r) { return r < R_HT ? old[r] : 0x80u + (u32)(r - R_HT); }
static int uncode(int c) { if (c & 0x80) return R_HT + (c & 31); for (int i = 0; i < 12; i++) if (old[i] == c || (i < 4 && old[i] == (c & ~4))) return i; return 0; }
static int slowest(void) { int i = five ? 4 : 0; if (home) for (int k = i; k < 12; k++) if (who.rates >> k & 1) return k; return i; }
static void rank(void) {
    int b = 0, s = 0, u = 0, bv = -1, sv = -1, uv = -1; for (int i = 0; i < rc.n; i++) { int v = rc.p[i] < 25 ? 0 : fast(rc.r[i]) * rc.p[i], w = rc.p[i] > 242 ? 100000 + fast(rc.r[i]) : rc.p[i]; if (v > bv) { s = b; sv = bv; b = i; bv = v; } else if (v > sv) { s = i; sv = v; } if (w >= uv) { u = i; uv = w; } } rc.best = b; rc.second = s; rc.sure = u;
}
static void pickable(void) {
    int hi = who.mcs ? 16 : 0; rc.n = 0; for (int i = 0; i < hi; i++) if (who.mcs >> i & 1 && (i < 8 || me.streams > 1)) rc.r[rc.n++] = (u8)(R_HT + i); if (!rc.n) for (int i = slowest(); i < 12; i++) if (who.rates >> i & 1) rc.r[rc.n++] = (u8)i; if (!rc.n) rc.r[rc.n++] = (u8)slowest(); memset(rc.p, 128, sizeof rc.p); rc.turn = 0; rank(); lastr = rc.r[rc.best];
}
static void score(int r, int good, int all) { for (int i = 0; i < rc.n; i++) if (rc.r[i] == r && all > 0) { rc.p[i] = (u8)((rc.p[i] * 7 + 255 * good / all) / 8); return; } }

// ---- sending
static int hlen(const u8 *f) { return (f[0] & 0x0C) == 8 ? 24 + ((f[1] & 3) == 3 ? 6 : 0) + ((f[0] & 0x80) ? 2 : 0) : (f[0] & 0x0C) == 4 ? 16 : 24; }
static u8 *spot(struct lane *l, u32 i) { return (u8 *)l->b.virt + i * 2048 + 34; }
static u8 *front(struct lane *l, u32 i) { return spot(l, i) - (l->f[i].how & 0x80 ? 2 : 0); }      // 0x80: moved up, so there's a gap where the card wants one
static void series(struct job *j, int slow, int multi) {       // what to try, how often, and what to try after that
    if (slow) { j->r[0] = j->r[1] = j->r[2] = j->r[3] = (u8)slowest(); j->t[0] = multi ? 1 : 8; return; }
    rank(); int a = rc.best, i = (int)((u32)++rc.turn / 24 % (u32)rc.n); j->r[0] = rc.r[a]; j->t[0] = 2; j->r[1] = rc.r[rc.second]; j->t[1] = 2; if (rc.turn % 24 == 0 && rc.r[i] != rc.r[a] && fast(rc.r[i]) * 255 > fast(rc.r[a]) * rc.p[a]) { j->r[0] = rc.r[i]; j->t[0] = 1; j->r[1] = rc.r[a]; }
    j->r[2] = rc.r[rc.sure]; j->t[2] = 3; j->r[3] = (u8)slowest(); j->t[3] = j->agg ? 0 : 3;
}
static int breath(int n, int r) { static const u8 den[] = { 0, 1, 2, 4, 8, 16, 32, 64 }; int need = MAX(256, fast(r) * den[who.density & 7] / 320); return n < need ? (need - n + 3) / 4 : 0; }     // in units of 4 bytes. It can't take short ones back to back, and neither can they
struct shot { int rts, multi; u32 dur[4], pr, rr; };
static struct shot plan(struct lane *l, struct job *j) {
    struct shot s = { .multi = front(l, j->i[0])[4] & 1 }; int low = five ? 4 : 0, sum = 0; for (int i = 0; i < j->n; i++) s.rts |= l->f[j->i[i]].how & WF_RTS;
    for (int i = 0; j->agg && i < j->n; i++) { int fl = l->f[j->i[i]].n + 4; sum += 4 + fl; if (i + 1 < j->n) sum += (4 - (fl & 3)) % 4 + breath(fl, j->r[0]) * 4; } if (j->agg) j->bytes = (u16)sum;
    if (who.prot && !five && j->t[1]) s.rts = 1; s.rr = code(five ? 8 : !(who.rates & 8) ? low : who.prot ? 3 : 8); for (int i = 0; i < 4; i++) { int ht = j->r[i] >= R_HT; s.dur[i] = (u32)MIN(airtime(j->r[i], j->bytes), 0x7FFF); s.pr |= (u32)((ht && wide) | (ht && who.sgi) << 1 | txc << 2) << i * 5; }
    return s;
}
static u8 *ready(struct lane *l, u32 x) { struct fr *f = &l->f[x]; f->st = 2; if (f->h & 2 && !(f->how & 0x80)) { u8 *p = spot(l, x); memmove(p - 2, p, f->h); f->how |= 0x80; } u8 *p = front(l, x); if (f->tries) p[1] |= 8; return p; }
static void ship(int k, struct job *j);
static int form(int k, struct job *j) {        // the next thing to send: one frame, or as many as make a good bundle
    struct lane *l = &q[k]; memset(j, 0, sizeof *j); j->n = 1; if (l->barred && !l->f[NF].st) {      // we gave up on one. Tell them not to wait for it
        u8 *p = spot(l, NF); memset(p, 0, 20); p[0] = 0x84; memcpy(p + 4, who.mac, 6); memcpy(p + 10, me.mac, 6); p[16] = 4; p[17] = (u8)(l->bartid << 4); p[18] = (u8)(l->bar << 4); p[19] = (u8)(l->bar >> 4); l->f[NF] = (struct fr){ .n = 20, .st = 1, .h = 16 }; l->barred = 0; j->i[0] = NF; j->bytes = 24; series(j, 1, 0); return 1;
    }
    u32 i = l->tail; while (i != l->head && l->f[i % NF].st != 1) i++; if (i == l->head) return 0; struct fr *a = &l->f[i % NF]; u8 *p = front(l, i % NF); j->i[0] = (u8)(i % NF); j->bytes = a->n + 4; if (!(a->how & WF_AGG)) { series(j, (p[0] & 0x0C) != 8 || a->how & WF_SAFE || p[4] & 1, p[4] & 1); return 1; }
    j->agg = 1; series(j, 0, 0); int edge = a->seq, most = MIN((8192 << (who.amp & 3)) - 1, 65535), bytes = a->n + 8; for (int m = 0; m < 3; m++) most = MIN(most, fast(j->r[m]) * 50);      // 4 ms, longer than that and somebody's going to talk over it
    for (u32 e = l->tail; e != l->head; e++) { struct fr *f = &l->f[e % NF]; if ((f->st == 1 || f->st == 2) && f->how & WF_AGG && f->tid == a->tid) { edge = f->seq; break; } }
    for (i++; i != l->head && j->n < 32; i++) {
        struct fr *f = &l->f[i % NF]; if (f->st != 1 || !(f->how & WF_AGG) || f->tid != a->tid) continue; if (((f->seq - edge) & 4095) >= a->win) break;
        int pv = l->f[j->i[j->n - 1]].n + 4, add = (4 - (pv & 3)) % 4 + breath(pv, j->r[0]) * 4 + f->n + 8; if (bytes + add > most) break; bytes += add; j->i[j->n++] = (u8)(i % NF);
    }
    if (j->n == 1) { j->agg = 0; j->r[3] = (u8)slowest(); j->t[3] = 3; } return 1;
}
static void push(int k) { struct lane *l = &q[k]; if (!live || me.bad || (looking && k != WQ_MGMT)) return; while (l->nj < 2 && form(k, &l->j[l->nj])) ship(k, &l->j[l->nj++]); }
static u8 *slot(int k) { struct lane *l = &q[k]; return !live || me.bad || gone || l->head - l->tail > NF - 4 ? 0 : spot(l, l->head % NF); }
static void send(int k, u32 n, int tid, int how) {
    struct lane *l = &q[k]; u8 *p = spot(l, l->head % NF); if (n > 1900 || n < 16) return; l->f[l->head % NF] = (struct fr){ .n = (u16)n, .seq = (u16)((p[22] | p[23] << 8) >> 4), .st = 1, .tid = (u8)tid, .how = (u8)(how & 7), .h = (u8)hlen(p), .win = (u8)(((how >> 8 & 63) + 1) * 2) }; l->head++; push(k);
}
// how it went. map: which ones of a bundle they got, counted from first. last, fails: how far down the list of speeds it got, and how often that one failed
static void settle(int k, int ok, int ba, int late, int again, u32 first, const u32 *map, int last, int fails) {
    struct lane *l = &q[k]; struct job j = l->j[0]; int good = 0, drop = -1, tid = 0; l->j[0] = l->j[1]; l->nj--; if (ok) wl_acked(); if (late) { int v = (int)(r32(0x30) >> 4 & 63); if (v < deep) m32(0x30, 0x3F0, v + 1); }
    for (int i = 0; i < j.n; i++) {
        struct fr *f = &l->f[j.i[i]]; int got = ok; if (j.agg) { u32 d = (f->seq - first) & 4095; got = ok && ba && d < 64 && map[d >> 5] >> (d & 31) & 1; } good += got; if (got || f->st != 2) { f->st = j.i[i] == NF ? 0 : 3; continue; }
        if ((f->how & WF_AGG && f->tries < 10) || (again && f->tries < 4)) { f->tries++; f->st = 1; continue; } nfail++; f->st = j.i[i] == NF ? 0 : 3; if (f->how & WF_AGG) { drop = f->seq; tid = f->tid; }
    }
    if (drop >= 0) { l->barred = 1; l->bartid = (u8)tid; l->bar = (u16)((drop + 1) & 4095); for (u32 e = l->tail; e != l->head; e++) { struct fr *f = &l->f[e % NF]; if ((f->st == 1 || f->st == 2) && f->how & WF_AGG && f->tid == tid) { l->bar = f->seq; break; } } }
    if (j.t[1]) { for (int i = 0; i < last; i++) score(j.r[i], 0, 1); if (fails && last == 0) score(j.r[0], 0, 1); score(j.r[last], good, j.n); if (good) lastr = j.r[last]; }
    while (l->tail != l->head && l->f[l->tail % NF].st == 3) l->tail++; push(k);
}

// ---- on and off a network, and how it's going
static int busy(void) { u32 v = r32(0x840); for (u32 i = 0; i < 5; i++) v |= r32(0xA00 + i * 4) & 3; return v != 0; }
static int chan(int c, int w, int sd, int quick) {
    (void)quick; if (me.bad || (me.two && c > 14)) return -EIO; deaf(); lanes_off(0); ch = c; wide = w; side = sd; five = c > 14; if (radio() && (gone || again(1) || radio())) { me.bad = 1; return -EIO; }
    filter(); rx_on(); live = 1; ints(1); for (int i = 0; i < 5; i++) push(i); return 0;
}
static int tune(void) { return 0; }      // it's done that every time it changed channel
static void stop(void) { if (!R) return; deaf(); lanes_off(1); if (!gone) { again(1); sleep(); } u16 c = pci_read16(&pd, 4); pci_write16(&pd, 4, c & ~4); }
static void scan(int on) { looking = on; if (live) filter(); if (!on) for (int i = 0; i < 5; i++) push(i); }
static void aim(const struct wlpeer *p) { who = *p; home = 1; slowslot = 0; lanes_off(1); name(0); turns(); filter(); pickable(); }
static void join(const struct wlpeer *p) {
    if (!p) { home = 0; slowslot = 0; memset(&who, 0, sizeof who); deaf(); lanes_off(1); chan(ch, wide, side, 1); return; } who = *p; name(who.aid); turns(); pickable(); if (who.slow && !five && !slowslot) { slowslot = 1; u32 us = TICKS; w32(0x1070, 20 * us); w32(0x8014, r32(0x8014) + 11 * us * 0x10001); } filter();
}
static void tick(int dbm) {
    (void)dbm; if (r32(0x4020) == ~0u) { me.bad = 1; stuck("the card fell off the bus"); return; } if (!live || looking) return; static int nth; ears(); if (++nth % 5 == 0) quiet(0); u64 t = now_ns(); for (int i = 0; i < 5; i++) if (q[i].nj && t - q[i].j[0].at > 3000000000ull) { stuck("sending, nothing leaves the card"); me.bad = 1; return; } for (int i = 0; i < rc.n; i++) if (rc.p[i] < 128) rc.p[i] += 6;
}
static int rate(void) { return lastr; }
static int report(char *b, int n, const char *is, const char *from, int fixed, int more, int floor) {
    int k = snprintf(b, (u64)n, "chip=%s\nrev=%d\nsettings=%s\nantennas=%x/%x\nstuck=%s\nirqs=%d%s\nheard=%u\nbent=%u\nodd=%u\nsent=%u\nunanswered=%u\nbunches=%u of %u\ncorrected=%d %d\nquiet=%d\nspeeds=", is, rev, from, txc, rxc, gone ? "the card is gone" : where, irqs, me.mute ? " (off)" : "", nheard, nbent, nodd, nsent, nfail, nbunch, nbunched, fixed, more, floor);
    for (int i = 0; i < rc.n && k < n - 16; i++) k += snprintf(b + k, (u64)(n - k), "%d:%d ", rc.r[i], rc.p[i] * 100 / 255); return k + snprintf(b + k, (u64)(n - k), "\n");
}
static void ourselves(void) {
    w32(0x8000, me.mac[0] | me.mac[1] << 8 | me.mac[2] << 16 | (u32)me.mac[3] << 24); w32(0x8004, (u32)(me.mac[4] | me.mac[5] << 8) | B(23) | B(27) | B(28)); w32(0x80E0, ~0u); w32(0x80E4, 0xFFFF); for (u32 i = 0; i < 128; i++) for (u32 k = 0; k < 32; k += 4) w32(0x8800 + i * 32 + k, k == 20 ? 7 : 0);      // it can do the encryption too, but not with keys nobody gave it
}
static int reach(struct pci_bar *b) {      // awake, no naps on the bus, and its registers where we can get at them
    for (u8 c = (u8)pci_read16(&pd, 0x34), t = 0; c >= 0x40 && t < 32; t++) { u16 h = pci_read16(&pd, c); if ((h & 255) == 1) { pci_write16(&pd, (u8)(c + 4), pci_read16(&pd, (u8)(c + 4)) & ~3u); nap(10); } if ((h & 255) == 16) pci_write16(&pd, (u8)(c + 0x10), pci_read16(&pd, (u8)(c + 0x10)) & ~3u); c = (u8)(h >> 8) & 0xFC; }
    if (pci_bar(&pd, 0, b) || !b->is_mmio) return 0; pci_write16(&pd, 4, pci_read16(&pd, 4) | 0x406); pci_write16(&pd, 0x40, pci_read16(&pd, 0x40) & 0xFF); R = pci_map_bar(b); if (!R) return 0; pci_enable_bus_master(&pd); driver_claim(&pd, "ath"); return 1;
}
