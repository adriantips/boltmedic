// ARP, DHCP, DNS and TCP, all from the calling side. Nobody can call us: there's nothing listening.
#include "ip.h"
#include "net.h"

#define SEC 1000000000ull
struct face faces[NFACE];
static struct netif *cards;
static netif_input_fn eat;
static u16 ipid;

static u32 rnd32(void) { u32 v; krand_bytes(&v, 4); return v; }

// ---- the cards
void netif_name_next(char name[8]) { static int n; snprintf(name, 8, "eth%d", n++); }
struct netif *netif_list(void) { return cards; }
struct netif *netif_default(void) { return cards; }
void netif_set_input(netif_input_fn f) { eat = f; }
void netif_register(struct netif *n) {
    n->next = cards; cards = n;
    for (struct face *f = faces; f < faces + NFACE; f++) if (!f->nif) {
        memset(f, 0, sizeof *f); f->nif = n; f->wifi = n->name[0] == 'w'; break;
    }
}
void netif_drop(struct netif *n) {
    for (struct netif **q = &cards; *q; q = &(*q)->next) if (*q == n) { *q = n->next; break; }
    for (struct face *f = faces; f < faces + NFACE; f++) if (f->nif == n) memset(f, 0, sizeof *f);
}
int netif_send(struct netif *n, const void *b, uint16_t len) {
    if (!n || !n->send) return -1;
    int r = n->send(n, b, len);
    if (r) n->tx_errors++; else { n->tx_packets++; n->tx_bytes += len; }
    return r;
}
void netif_poll_all(void) {
    static int in; if (in) return; in = 1;
    for (struct netif *n = cards, *next; n; n = next) { next = n->next; if (n->poll) n->poll(n); }
    in = 0;
}
void netif_rx(struct netif *n, const uint8_t *b, uint16_t len) {
    n->rx_packets++; n->rx_bytes += len;
    if (n->rx_packets < 4096) { u64 t = rdtsc(); krand_stir(&t, 8); }       // when things arrive is hard to guess
    if (n->rx_hook && n->rx_hook(n, b, len)) return;
    if (eat) eat(n, b, len);
}
int face_alive(struct face *f, u32 xid) { return f->nif && f->state == F_OK && f->xid == xid; }

// ---- ARP
static void arp_say(struct face *f, int op, const u8 *mac, u32 ip) {
    u8 b[60] = { 0 };
    memset(b, 0xFF, 6); if (op == 2) memcpy(b, mac, 6);
    memcpy(b + 6, f->nif->mac, 6); b[12] = 8; b[13] = 6;
    static const u8 h[6] = { 0, 1, 8, 0, 6, 4 }; memcpy(b + 14, h, 6); b[21] = (u8)op;
    memcpy(b + 22, f->nif->mac, 6); p32(b + 28, f->ip); if (op == 2) memcpy(b + 32, mac, 6); p32(b + 38, ip);
    netif_send(f->nif, b, 60);
}
static void arp_keep(struct face *f, u32 ip, const u8 *mac, int fresh) {
    int old = 0;
    for (int i = 0; i < 16; i++) {
        if (f->arp[i].ip == ip) { old = i; fresh = 1; break; }
        if (f->arp[i].at < f->arp[old].at) old = i;
    }
    if (!fresh) return;
    f->arp[old].ip = ip; memcpy(f->arp[old].mac, mac, 6); f->arp[old].at = now_ns();
}
static int arp_know(struct face *f, u32 ip, u8 *mac) {
    u64 t = now_ns();
    for (int i = 0; i < 16; i++) if (f->arp[i].ip == ip && t - f->arp[i].at < 600 * SEC) {
        static u64 asked;
        if (t - f->arp[i].at > 60 * SEC && t - asked > SEC) { asked = t; arp_say(f, 1, 0, ip); }    // still there?
        memcpy(mac, f->arp[i].mac, 6); return 1;
    }
    return 0;
}
static void arp_in(struct face *f, const u8 *b, u32 n) {
    if (n < 28 || b[0] || b[1] != 1 || b[2] != 8 || b[3] || !f->ip) return;
    u32 from = g32(b + 14), to = g32(b + 24);
    if (!from || from == f->ip) return;
    arp_keep(f, from, b + 8, to == f->ip);
    if (b[7] == 1 && to == f->ip) arp_say(f, 2, b + 8, from);
}

// ---- IP
static u32 sum(const u8 *b, u32 n, u32 s) { for (; n > 1; b += 2, n -= 2) s += (u32)b[0] << 8 | b[1]; if (n) s += (u32)b[0] << 8; return s; }
static u16 fold(u32 s) { while (s >> 16) s = (s & 0xFFFF) + (s >> 16); return (u16)~s; }
static u32 pseudo(u32 a, u32 b, int proto, u32 n) { return (a >> 16) + (a & 0xFFFF) + (b >> 16) + (b & 0xFFFF) + (u32)proto + n; }

// b has 34 empty bytes in front of n bytes of payload
static int ip_out(struct face *f, u32 to, int proto, u8 *b, u32 n) {
    if (!f->nif) return -1;
    if (to == ~0u) memset(b, 0xFF, 6);
    else {
        u32 hop = !f->mask || (to & f->mask) == (f->ip & f->mask) ? to : f->gw;
        if (!arp_know(f, hop, b)) { arp_say(f, 1, 0, hop); return -1; }
    }
    memcpy(b + 6, f->nif->mac, 6); b[12] = 8; b[13] = 0;
    u8 *h = b + 14; u32 len = n + 20; ipid++;
    h[0] = 0x45; h[1] = 0; h[2] = (u8)(len >> 8); h[3] = (u8)len; h[4] = (u8)(ipid >> 8); h[5] = (u8)ipid; h[6] = h[7] = 0;
    h[8] = 64; h[9] = (u8)proto; h[10] = h[11] = 0; p32(h + 12, f->ip); p32(h + 16, to);
    u16 c = fold(sum(h, 20, 0)); h[10] = (u8)(c >> 8); h[11] = (u8)c;
    u32 all = len + 14; if (all < 60) { memset(b + all, 0, 60 - all); all = 60; }
    return netif_send(f->nif, b, (u16)all);
}
static int udp_out(struct face *f, u32 to, u16 sp, u16 dp, u8 *b, u32 n) {        // 42 empty bytes in front
    u8 *u = b + 34; n += 8;
    u[0] = (u8)(sp >> 8); u[1] = (u8)sp; u[2] = (u8)(dp >> 8); u[3] = (u8)dp; u[4] = (u8)(n >> 8); u[5] = (u8)n; u[6] = u[7] = 0;
    u16 c = fold(sum(u, n, pseudo(f->ip, to, 17, n))); if (!c) c = 0xFFFF; u[6] = (u8)(c >> 8); u[7] = (u8)c;
    return ip_out(f, to, 17, b, n);
}

// ---- DHCP. Runs by itself: a cable goes in, an address comes out
static void dhcp_say(struct face *f, int type, u32 to) {
    u8 b[42 + 320] = { 0 }, *m = b + 42, *o = m + 240;
    m[0] = m[1] = 1; m[2] = 6; p32(m + 4, f->xid); if (!f->ip && f->tries & 1) m[10] = 0x80;     // some only hear broadcasts, some only the other thing
    if (f->ip) p32(m + 12, f->ip);
    memcpy(m + 28, f->nif->mac, 6); p32(m + 236, 0x63825363);
    *o++ = 53; *o++ = 1; *o++ = (u8)type;
    if (type == 3 && !f->ip) { *o++ = 50; *o++ = 4; p32(o, f->offer); o += 4; *o++ = 54; *o++ = 4; p32(o, f->server); o += 4; }
    *o++ = 12; *o++ = 9; memcpy(o, "boltmedic", 9); o += 9;
    *o++ = 55; *o++ = 4; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51; *o = 255;
    udp_out(f, to, 68, 67, b, 300);
}
static void dhcp_in(struct face *f, const u8 *m, u32 n) {
    if (n < 244 || m[0] != 2 || g32(m + 4) != f->xid || memcmp(m + 28, f->nif->mac, 6) || g32(m + 236) != 0x63825363) return;
    u32 mask = 0, gw = 0, dns[2] = { 0 }, who = 0, lease = 3600; int type = 0;
    for (const u8 *o = m + 240, *e = m + n; o < e && *o != 255; ) {
        if (!*o) { o++; continue; }
        if (e - o < 2 || e - o < 2 + o[1]) break;
        int l = o[1]; const u8 *v = o + 2;
        if (*o == 53 && l) type = v[0];
        if (*o == 1 && l > 3) mask = g32(v);
        if (*o == 3 && l > 3) gw = g32(v);
        if (*o == 6 && l > 3) { dns[0] = g32(v); if (l > 7) dns[1] = g32(v + 4); }
        if (*o == 54 && l > 3) who = g32(v);
        if (*o == 51 && l > 3) lease = g32(v);
        o += 2 + l;
    }
    u64 t = now_ns(); u32 mine = g32(m + 16);
    if (type == 2 && f->state == F_ASK && mine) { f->offer = mine; f->server = who; f->state = F_WANT; f->tries = 0; f->next = t; }
    if (type == 6 && f->state != F_ASK) { f->ip = 0; f->state = F_ASK; f->tries = 0; f->next = t + SEC; }
    if (type != 5 || (f->state != F_WANT && f->state != F_OK) || !mine) return;
    lease = MIN(MAX(lease, 60u), 0x7FFFFFFFu);
    if (f->state != F_OK) { f->since = t; f->flops = 0; f->rest = 0; memset(f->arp, 0, sizeof f->arp); }
    f->ip = mine; f->mask = mask ? mask : 0xFFFFFF00; f->gw = gw ? gw : who; f->dns[0] = dns[0]; f->dns[1] = dns[1];
    f->next = t + lease / 2 * SEC; f->dies = t + lease * SEC;
    if (f->state != F_OK) { f->state = F_OK; arp_say(f, 1, 0, f->gw); kprintf("[net] %s: %u.%u.%u.%u\n", f->nif->name, mine >> 24, mine >> 16 & 255, mine >> 8 & 255, mine & 255); }
}
static void dhcp_step(struct face *f) {
    u64 t = now_ns();
    if (!f->nif->link_up) { if (f->state) { f->state = F_DOWN; f->ip = 0; } return; }
    if (f->state == F_DOWN) { f->state = F_ASK; f->ip = 0; f->tries = 0; f->xid = rnd32(); f->next = t; f->since = t; }
    if (t < f->next) return;
    if (f->state == F_ASK)  { dhcp_say(f, 1, ~0u); f->next = t + (1ull << MIN(f->tries, 3)) * SEC; f->tries++; }
    else if (f->state == F_WANT) { if (f->tries > 3) { f->state = F_ASK; f->tries = 0; return; } dhcp_say(f, 3, ~0u); f->next = t + SEC; f->tries++; }
    else { if (t > f->dies) { f->state = F_DOWN; f->ip = 0; return; } dhcp_say(f, 3, ~0u); f->next = t + MAX((f->dies - t) / 4, 15 * SEC); }
}

// ---- DNS
static struct { u16 id, port; int n; u32 ip[4]; struct waitq wq; } q;
static const u8 *skip(const u8 *p, const u8 *e) { while (p < e && *p) { if (*p >= 0xC0) return p + 2; p += *p + 1; } return p + 1; }
static void dns_in(const u8 *b, u32 n) {
    if (n < 12 || !q.id || (b[0] << 8 | b[1]) != q.id || !(b[2] & 0x80)) return;
    if (b[3] & 15) { q.n = (b[3] & 15) == 3 ? -1 : 0; wq_wake(&q.wq, 0); return; }
    int qs = b[4] << 8 | b[5], as = b[6] << 8 | b[7]; const u8 *p = b + 12, *e = b + n; int got = 0;
    while (qs-- > 0 && p < e) p = skip(p, e) + 4;
    while (as-- > 0 && p < e) {
        p = skip(p, e); if (e - p < 10) break;
        int type = p[0] << 8 | p[1], l = p[8] << 8 | p[9]; p += 10; if (e - p < l) break;
        if (type == 1 && l == 4 && got < 4) q.ip[got++] = g32(p);
        p += l;
    }
    q.n = got; wq_wake(&q.wq, 0);
}
// how many addresses, -1 if there's no such name, 0 if nobody answered
int dns_ask(struct face *f, const char *host, u32 *out, int max) {
    u8 b[42 + 300]; u32 xid = f->xid;
    for (int t = 0; t < 5; t++) {
        q.n = 0; q.id = (u16)(rnd32() | 1); q.port = (u16)(20000 + rnd32() % 40000);
        u32 to[4] = { f->dns[0], f->dns[1], t > 1 ? ip4(1, 1, 1, 1) : 0, t > 1 ? ip4(8, 8, 8, 8) : 0 };
        if (!to[0] && !to[1]) { to[0] = f->gw; to[2] = ip4(1, 1, 1, 1); }
        for (int s = 0; s < 4; s++) {
            if (!to[s]) continue;
            memset(b, 0, sizeof b); u8 *m = b + 42, *p = m + 12;
            m[0] = (u8)(q.id >> 8); m[1] = (u8)q.id; m[2] = 1; m[5] = 1;
            for (const char *h = host; *h; ) { u8 *l = p++; while (*h && *h != '.' && p < m + 280) *p++ = (u8)*h++; *l = (u8)(p - l - 1); if (*h) h++; }
            *p++ = 0; *p++ = 0; *p++ = 1; *p++ = 0; *p++ = 1;
            udp_out(f, to[s], q.port, 53, b, (u32)(p - m));
        }
        u64 end = now_ns() + (t ? 1500000000ull : 700000000ull);        // the first one may only have woken up ARP
        while (!q.n && now_ns() < end) sleep_on(&q.wq, end);
        if (!face_alive(f, xid) || q.n) break;
    }
    int n = MIN(q.n, max); q.id = 0; for (int i = 0; i < n; i++) out[i] = q.ip[i];
    return n;
}

// ---- TCP
#define TXR 65536u
#define RXR 65536u
enum { T_SYN, T_UP, T_FIN };
struct tcp_conn {
    struct face *f; u32 xid, ip; u16 lp, pp; int state, dead, theirs_done;
    u8 *tx, *rx;
    u32 una, nxt, end, wnd, mss, cwnd, thresh;              // una..end is in tx, up to nxt it's on its way
    u32 rcv, rd, told; struct { u32 a, b; } ahead[8]; int nahead;       // what came too early
    u64 at, good; u32 rto; int dup; u32 srtt, var, timed; u64 timed_at;
    struct waitq wq;
};
static struct tcp_conn *conns[4];
#define DIFF(a, b) ((i32)((a) - (b)))

static void seg(struct tcp_conn *c, int fl, u32 seq, u32 n) {
    u8 b[34 + 24 + 1460], *t = b + 34; u32 h = fl & 2 ? 24 : 20;
    t[0] = (u8)(c->lp >> 8); t[1] = (u8)c->lp; t[2] = (u8)(c->pp >> 8); t[3] = (u8)c->pp; p32(t + 4, seq); p32(t + 8, fl & 16 ? c->rcv : 0);
    u32 w = MIN(RXR - (c->rcv - c->rd), 65535u); c->told = c->rcv + w;
    t[12] = (u8)(h << 2); t[13] = (u8)fl; t[14] = (u8)(w >> 8); t[15] = (u8)w; t[16] = t[17] = t[18] = t[19] = 0;
    if (fl & 2) { t[20] = 2; t[21] = 4; t[22] = 1400 >> 8; t[23] = 1400 & 255; }
    for (u32 i = 0; i < n; i++) t[h + i] = c->tx[(seq + i) % TXR];
    u16 s = fold(sum(t, h + n, pseudo(c->f->ip, c->ip, 6, h + n))); t[16] = (u8)(s >> 8); t[17] = (u8)s;
    ip_out(c->f, c->ip, 6, b, h + n);
}
static void arm(struct tcp_conn *c) { c->at = now_ns() + c->rto * 1000000ull; }
static void push(struct tcp_conn *c) {
    if (c->state != T_UP) return;
    u32 room = MIN(c->wnd, c->cwnd);
    while (c->nxt != c->end && c->nxt - c->una < room) {
        u32 left = c->end - c->nxt, n = MIN(MIN(left, c->mss), room - (c->nxt - c->una));
        if (n < c->mss && n < left && c->nxt != c->una) break;      // no crumbs
        if (c->nxt == c->una) arm(c);
        if (!c->timed_at) { c->timed = c->nxt; c->timed_at = now_ns(); }
        seg(c, 0x18, c->nxt, n); c->nxt += n;
    }
    if (c->una != c->end && !c->at) arm(c);                 // nothing fits: ask again later
}
static void rang(struct tcp_conn *c) {                      // the timer went off
    u64 t = now_ns();
    if (t - c->good > 25 * SEC) { c->dead = 1; wq_wake(&c->wq, 0); return; }
    c->rto = MIN(c->rto * 2, 6000u); c->timed_at = 0; c->dup = 0; arm(c);
    if (c->state == T_SYN) { seg(c, 2, c->una, 0); return; }
    if (c->una == c->end) { c->at = 0; return; }
    c->thresh = MAX((c->nxt - c->una) / 2, 2 * c->mss); c->cwnd = c->mss;
    u32 n = MIN(c->end - c->una, c->wnd ? c->mss : 1u); seg(c, 0x18, c->una, n); if (DIFF(c->una + n, c->nxt) > 0 || c->wnd) c->nxt = c->una + n;
}
static void tcp_in(struct face *f, u32 from, const u8 *t, u32 n) {
    if (n < 20) return;
    u32 h = (t[12] >> 4) * 4u; if (h < 20 || h > n || fold(sum(t, n, pseudo(from, f->ip, 6, n)))) return;
    u16 sp = (u16)(t[0] << 8 | t[1]), dp = (u16)(t[2] << 8 | t[3]); struct tcp_conn *c = 0;
    for (int i = 0; i < 4; i++) if (conns[i] && conns[i]->f == f && conns[i]->ip == from && conns[i]->pp == sp && conns[i]->lp == dp) c = conns[i];
    if (!c || c->dead) return;
    u32 seq = g32(t + 4), ack = g32(t + 8), wnd = (u32)t[14] << 8 | t[15]; int fl = t[13]; const u8 *d = t + h; n -= h; u64 now = now_ns();
    if (c->state == T_SYN) {
        if (!(fl & 16) || ack != c->una + 1) return;
        if (fl & 4) { c->dead = 1; wq_wake(&c->wq, 0); return; }
        if (!(fl & 2)) return;
        for (u32 o = 20; o + 1 < h && t[o]; o += t[o] == 1 ? 1 : MAX(t[o + 1], 2)) if (t[o] == 2 && o + 3 < h) c->mss = MIN(MAX((u32)t[o + 2] << 8 | t[o + 3], 200u), 1400u);
        c->una = c->nxt = c->end = ack; c->rcv = c->rd = seq + 1; c->wnd = wnd; c->cwnd = 10 * c->mss; c->thresh = TXR; c->state = T_UP; c->at = 0; c->good = now;
        seg(c, 16, c->nxt, 0); wq_wake(&c->wq, 0); return;
    }
    if (fl & 4) { if (seq == c->rcv) { c->dead = 1; wq_wake(&c->wq, 0); } return; }
    if (fl & 16 && DIFF(ack, c->una) >= 0 && DIFF(ack, c->end) <= 0) {
        if (DIFF(ack, c->una) > 0) {
            if (c->timed_at && DIFF(ack, c->timed) > 0) {
                u32 ms = (u32)((now - c->timed_at) / 1000000); c->timed_at = 0;
                if (!c->srtt) { c->srtt = ms + 1; c->var = ms / 2; } else { u32 e = ms > c->srtt ? ms - c->srtt : c->srtt - ms; c->var = (3 * c->var + e) / 4; c->srtt = (7 * c->srtt + ms) / 8 + 1; }
            }
            u32 got = ack - c->una; c->cwnd = MIN(c->cwnd + (c->cwnd < c->thresh ? got : c->mss * c->mss / c->cwnd + 1), TXR);
            c->una = ack; if (DIFF(c->nxt, ack) < 0) c->nxt = ack; c->dup = 0; c->good = now; c->rto = MIN(MAX(c->srtt + 4 * c->var, 250u), 3000u); if (c->una == c->end) c->at = 0; else arm(c);
        } else if (!n && wnd == c->wnd && c->una != c->nxt && ++c->dup == 3) {
            c->thresh = MAX((c->nxt - c->una) / 2, 2 * c->mss); c->cwnd = c->thresh; c->timed_at = 0; seg(c, 0x18, c->una, MIN(c->end - c->una, c->mss)); arm(c);
        }
        if (wnd && !c->wnd) c->good = now;
        c->wnd = wnd; if (c->una == c->end) c->good = now;
        push(c); wq_wake(&c->wq, 0);
    }
    u32 fin = seq + n; if (!n && !(fl & 1)) { if (seq == c->rcv - 1) seg(c, 16, c->nxt, 0); return; }      // are you still there? Yes
    int off = DIFF(seq, c->rcv); if (off < 0) { u32 cut = MIN((u32)-off, n); d += cut; n -= cut; off = 0; seq = c->rcv; }
    u32 room = RXR - (c->rcv - c->rd);
    if (n && (u32)off < room) {
        n = MIN(n, room - (u32)off); for (u32 i = 0; i < n; i++) c->rx[(seq + i) % RXR] = d[i];
        if (off) { if (c->nahead < 8) { c->ahead[c->nahead].a = seq; c->ahead[c->nahead++].b = seq + n; } }
        else {
            c->rcv = seq + n;
            for (int i = 0; i < c->nahead; i++) if (DIFF(c->ahead[i].a, c->rcv) <= 0) { if (DIFF(c->ahead[i].b, c->rcv) > 0) c->rcv = c->ahead[i].b; c->ahead[i] = c->ahead[--c->nahead]; i = -1; }
        }
        wq_wake(&c->wq, 0);
    }
    if (fl & 1 && fin == c->rcv && !c->theirs_done) { c->rcv++; c->theirs_done = 1; wq_wake(&c->wq, 0); }
    seg(c, 16, c->nxt, 0);
}
static void tcp_free(struct tcp_conn *c) { for (int i = 0; i < 4; i++) if (conns[i] == c) conns[i] = 0; kfree(c->tx); kfree(c->rx); kfree(c); }
static int broken(struct tcp_conn *c) { return c->dead || !face_alive(c->f, c->xid); }

struct tcp_conn *tcp_open(struct face *f, u32 ip, u16 port, u32 ms) {
    int s = 0; while (s < 4 && conns[s]) s++;
    if (s == 4) return 0;
    struct tcp_conn *c = kzalloc(sizeof *c); if (!c) return 0;
    c->tx = kmalloc(TXR); c->rx = kmalloc(RXR); if (!c->tx || !c->rx) { tcp_free(c); return 0; }
    c->f = f; c->xid = f->xid; c->ip = ip; c->pp = port; c->lp = (u16)(20000 + rnd32() % 40000); c->una = c->nxt = c->end = rnd32(); c->mss = 536; c->rto = 500; c->good = now_ns(); conns[s] = c;
    u64 end = now_ns() + ms * 1000000ull; u8 mac[6]; u32 hop = (ip & f->mask) == (f->ip & f->mask) ? ip : f->gw;
    for (int i = 0; i < 8 && !arp_know(f, hop, mac) && !broken(c); i++) { arp_say(f, 1, 0, hop); u64 e = now_ns() + 250000000; while (now_ns() < e && !arp_know(f, hop, mac)) sleep_for(2000000); }
    seg(c, 2, c->una, 0); arm(c);
    while (c->state == T_SYN && !broken(c) && now_ns() < end) sleep_on(&c->wq, end);
    if (c->state != T_UP || broken(c)) { tcp_free(c); return 0; }
    return c;
}
int tcp_send(struct tcp_conn *c, const void *b, u32 n) {
    const u8 *p = b;
    for (u32 i = 0; i < n; ) {
        if (broken(c)) return -1;
        u32 room = TXR - (c->end - c->una); if (!room) { sleep_on(&c->wq, now_ns() + SEC); continue; }
        u32 k = MIN(room, n - i); for (u32 j = 0; j < k; j++) c->tx[(c->end + j) % TXR] = p[i + j];
        c->end += k; i += k; push(c);
    }
    return (int)n;
}
int tcp_recv(struct tcp_conn *c, void *b, u32 cap, u32 ms) {
    u64 end = now_ns() + ms * 1000000ull;
    while (c->rcv - c->theirs_done == c->rd) {
        if (broken(c)) return -1;
        if (c->theirs_done) return 0;
        if (now_ns() >= end) return TCP_AGAIN;
        sleep_on(&c->wq, end);
    }
    u32 n = MIN(cap, c->rcv - (u32)c->theirs_done - c->rd); u8 *o = b;
    for (u32 i = 0; i < n; i++) o[i] = c->rx[(c->rd + i) % RXR];
    c->rd += n;
    if (!broken(c) && DIFF(c->rcv + MIN(RXR - (c->rcv - c->rd), 65535u), c->told) >= (i32)(RXR / 4)) seg(c, 16, c->nxt, 0);      // room again
    return (int)n;
}
void tcp_close(struct tcp_conn *c) {
    if (!c) return;
    u64 end = now_ns() + 300000000; while (c->una != c->end && !broken(c) && now_ns() < end) sleep_on(&c->wq, end);
    if (!broken(c)) seg(c, 0x14, c->nxt, 0);        // no long goodbyes
    tcp_free(c);
}

// ---- all of it
static void input(struct netif *n, const uint8_t *b, uint16_t len) {
    struct face *f = faces; while (f < faces + NFACE && f->nif != n) f++;
    if (f == faces + NFACE || len < 34 || b[12] != 8) return;
    if (b[13] == 6) { arp_in(f, b + 14, len - 14u); return; }
    if (b[13]) return;
    const u8 *h = b + 14; u32 hl = (h[0] & 15) * 4u, n2 = (u32)h[2] << 8 | h[3];
    if (h[0] >> 4 != 4 || hl < 20 || n2 < hl || n2 > len - 14u || fold(sum(h, hl, 0)) || h[6] & 0x3F || h[7]) return;     // no jigsaw puzzles
    u32 from = g32(h + 12), to = g32(h + 16); const u8 *p = h + hl; n2 -= hl;
    if (h[9] == 17 && n2 > 8) {
        u32 l = (u32)p[4] << 8 | p[5]; int sp = p[0] << 8 | p[1], dp = p[2] << 8 | p[3]; if (l < 8 || l > n2 || ((p[6] | p[7]) && fold(sum(p, l, pseudo(from, to, 17, l))))) return;
        if (sp == 67 && dp == 68) dhcp_in(f, p + 8, l - 8);
        else if (sp == 53 && dp == q.port && to == f->ip) dns_in(p + 8, l - 8);
        return;
    }
    if (!f->ip || to != f->ip) return;
    if (h[9] == 6) tcp_in(f, from, p, n2);
    if (h[9] == 1 && n2 >= 8 && n2 <= 1480 && p[0] == 8 && !fold(sum(p, n2, 0))) {        // ping
        u8 o[34 + 1480]; memcpy(o + 34, p, n2); o[34] = 0; o[36] = o[37] = 0; u16 c = fold(sum(o + 34, n2, 0)); o[36] = (u8)(c >> 8); o[37] = (u8)c; ip_out(f, from, 1, o, n2);
    }
}
void ip_init(void) { netif_set_input(input); }
void ip_step(void) {
    netif_poll_all();
    for (struct face *f = faces; f < faces + NFACE; f++) if (f->nif) dhcp_step(f);
    u64 t = now_ns(); for (int i = 0; i < 4; i++) if (conns[i] && conns[i]->at && t > conns[i]->at && !conns[i]->dead) rang(conns[i]);
}
