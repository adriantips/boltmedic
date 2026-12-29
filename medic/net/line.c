// The line to the ward from a real PC: a WebSocket in TLS 1.3 in TCP. Inside is what COM2 carries in an emulator.
#include "ip.h"
#include "tls.h"
#include "x509.h"
#include "wpa.h"
#include "line.h"

#ifndef WARD_HOST
#define WARD_HOST "ward-bjsyk.sprites.app"
#endif
#ifndef WARD_PORT
#define WARD_PORT 443
#endif
#ifndef WARD_IP
#define WARD_IP 0                               // tests have a ward of their own
#endif
#ifndef BUILT
#define BUILT 20261229
#endif
#define SEC 1000000000ull
#define RING 65536u

int line_state; const char *line_why = "";
static char said[160];
static u8 in[RING], out[RING]; static u32 ih, it, oh, ot;
static int gen, up, wake;
static struct waitq wq;

int line_up(void) { return up; }
int line_get(void) { return ih == it ? -1 : in[ih++ % RING]; }
void line_put(const void *b, u32 n) {
    if (!up) return;
    if (RING - (ot - oh) < n) { up = 0; return; }       // it doesn't listen any more
    for (u32 i = 0; i < n; i++) out[ot++ % RING] = ((const u8 *)b)[i];
}
void line_wake(void) { if (line_state == L_REST) { wake = 1; wq_wake(&wq, 0); } }

// ---- what day it is. The clock in a PC may be anywhere on Earth, or stuck in 2002
static int cmos(int r) { outb(0x70, (u8)r); return inb(0x71); }
static u64 day_code(i64 z) {                    // days since 1970, as YYYYMMDD
    z += 719468; i64 era = z / 146097; u64 d = (u64)(z - era * 146097), y = (d - d / 1460 + d / 36524 - d / 146096) / 365, n = d - (365 * y + y / 4 - y / 100), m = (5 * n + 2) / 153;
    u64 mon = m < 10 ? m + 3 : m - 9; return (y + (u64)era * 400 + (mon <= 2)) * 10000 + mon * 100 + n - (153 * m + 2) / 5 + 1;
}
static i64 days(int y, int m, int d) {
    y -= m <= 2; i64 era = y / 400; int e = y - (int)era * 400, n = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; return era * 146097 + e * 365 + e / 4 - e / 100 + n - 719468;
}
void x509_today(uint64_t *from, uint64_t *to) {
    int v[3] = { 0 }, was[3], bcd;
    for (int i = 0; i < 5; i++) {
        for (int k = 0; k < 1000 && cmos(10) & 0x80; k++) delay_us(10);
        memcpy(was, v, sizeof v); v[0] = cmos(9); v[1] = cmos(8); v[2] = cmos(7); if (i && !memcmp(was, v, sizeof v)) break;
    }
    bcd = !(cmos(11) & 4); for (int i = 0; bcd && i < 3; i++) v[i] = (v[i] >> 4) * 10 + (v[i] & 15);
    i64 built = days(BUILT / 10000, BUILT / 100 % 100, BUILT % 100), now = days(2000 + v[0] % 100, MIN(MAX(v[1], 1), 12), MIN(MAX(v[2], 1), 31));
    if (now < built - 1) { *from = (u64)BUILT * 1000000; *to = 99991231235959ull; return; }     // it's at least the day this was made
    *from = day_code(now - 1) * 1000000; *to = day_code(now + 1) * 1000000 + 235959;
}

// ---- WebSocket
static void base64(char *o, const u8 *b, int n) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < n; i += 3) {
        u32 v = (u32)b[i] << 16 | (i + 1 < n ? (u32)b[i + 1] << 8 : 0) | (i + 2 < n ? b[i + 2] : 0);
        *o++ = t[v >> 18]; *o++ = t[v >> 12 & 63]; *o++ = i + 1 < n ? t[v >> 6 & 63] : '='; *o++ = i + 2 < n ? t[v & 63] : '=';
    }
    *o = 0;
}
static const char *head_of(const char *h, const char *name) {           // a header's value, whatever the case of its name
    for (const char *p = h; (p = strchr(p, '\n')); ) {
        p++; int i = 0; while (name[i] && (p[i] | 32) == name[i]) i++;
        if (!name[i] && p[i] == ':') { p += i + 1; while (*p == ' ') p++; return p; }
    }
    return 0;
}
static int hello(struct tls_conn *t) {
    static char b[4096]; char key[32], want[40]; u8 r[20]; int n, have = 0, k;
    krand_bytes(r, 16); base64(key, r, 16);
    n = snprintf(b, sizeof b, "GET /line HTTP/1.1\r\nHost: " WARD_HOST "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: BoltMedic\r\n\r\n", key);
    if (tls_send(t, b, (u32)n) < 0) return -1;
    k = snprintf(b, sizeof b, "%s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key); sha1(b, (u32)k, r); base64(want, r, 20);
    u64 end = now_ns() + 40 * SEC; char *e = 0;         // a Sprite that slept needs a moment
    while (!e && have < (int)sizeof b - 1 && now_ns() < end) {
        k = tls_recv(t, b + have, 1, 1000); if (k == TCP_AGAIN) continue;       // one by one, what comes after isn't HTTP any more
        if (k <= 0) return -1;
        have += k; b[have] = 0; if (have > 3 && !memcmp(b + have - 4, "\r\n\r\n", 4)) e = b + have;
    }
    if (!e) return -1;
    const char *a = head_of(b, "sec-websocket-accept");
    if (!strncmp(b, "HTTP/1.1 101", 12)) { if (a && !strncmp(a, want, 28)) return 0; line_why = "that isn't the ward"; return -1; }
    snprintf(said, sizeof said, "the ward says %.3s", have > 12 ? b + 9 : "?"); line_why = said;
    const char *l = head_of(b, "content-length"); int more = l ? atoi(l) : 0, got = 0; if (more <= 0 || more > 400) return -1;
    static char w[512]; end = now_ns() + 3 * SEC; while (got < more && now_ns() < end) { k = tls_recv(t, w + got, (u32)(more - got), 1000); if (k == TCP_AGAIN) continue; if (k <= 0) break; got += k; } w[got] = 0;
    char *q = strstr(w, "\"error\": \""); if (!q) return -1;
    int i = 0; for (q += 10; *q && *q != '"' && i < (int)sizeof said - 1; q++) said[i++] = *q >= 32 && *q < 127 ? *q : ' '; said[i] = 0;
    return -2;                                  // it's there, but it doesn't want us now
}
static int ws_send(struct tls_conn *t, int op, const u8 *b, u32 n) {
    static u8 f[8 + 8192]; u8 m[4]; u32 h = 2; if (n > 8192) return -1;
    krand_bytes(m, 4); f[0] = (u8)(0x80 | op); if (n < 126) f[1] = (u8)(0x80 | n); else { f[1] = 0x80 | 126; f[2] = (u8)(n >> 8); f[3] = (u8)n; h = 4; }
    memcpy(f + h, m, 4); h += 4; for (u32 i = 0; i < n; i++) f[h + i] = b[i] ^ m[i & 3];
    return tls_send(t, f, h + n);
}
// Until it breaks. 1: the ward sent us to bed, 2: it can't do anything for us
static int talk(struct tls_conn *t, struct face *f, u32 xid) {
    static u8 b[8192], ctl[126]; u8 h[10]; int hn = 0, op = 0, mask = 0, rest = 0; u32 cn = 0; u64 left = 0, heard = now_ns(), asked = heard;
    while (up && face_alive(f, xid)) {
        while (oh != ot) { u32 n = 0; while (oh != ot && n < 8192) b[n++] = out[oh++ % RING]; if (ws_send(t, 2, b, n) < 0) return 0; }
        u64 now = now_ns();
        if (now - heard > 70 * SEC) return 0;
        if (now - asked > 25 * SEC) { asked = now; if (ws_send(t, 9, 0, 0) < 0) return 0; }
        int n = tls_recv(t, b, sizeof b, 20); if (n == TCP_AGAIN) continue;
        if (n <= 0) return rest;
        heard = now_ns();
        for (int i = 0; i < n; ) {
            if (!left) {                        // a frame's first few bytes say how long it is
                h[hn++] = b[i++]; if (hn < 2) continue;
                int l = h[1] & 127, need = 2 + (l == 126 ? 2 : l == 127 ? 8 : 0); if (hn < need) continue;
                left = (u64)l; if (l > 125) { left = 0; for (int k = 2; k < need; k++) left = left << 8 | h[k]; }
                op = h[0] & 15; mask = h[1] >> 7; hn = 0; cn = 0; if (mask || left > 1u << 20 || (op & 8 && left > 125)) return 0;
            } else {
                u32 k = (u32)MIN(left, (u64)(n - i)); left -= k;
                if (op & 8) { memcpy(ctl + cn, b + i, k); cn += k; i += (int)k; }
                else while (k--) { while (it - ih >= RING) { sleep_for(2000000); if (!up) return 0; } in[it++ % RING] = b[i++]; }
            }
            if (left || hn) continue;
            if (op == 9 && ws_send(t, 10, ctl, cn) < 0) return 0;
            if (op == 8) { rest = cn > 1 && ctl[0] == 15 ? ctl[1] - 159 : 0; ws_send(t, 8, ctl, MIN(cn, 2u)); return rest; }       // 4000: nothing going on, so it hung up. 4001: we're the wrong build
        }
    }
    return 0;
}

// ---- calling
extern const u8 *const roots[][2];
static struct face *way_out(void) {             // a cable is better than the air, and any is better than one that just failed
    struct face *best = 0; int top = -1; u64 t = now_ns();
    for (struct face *f = faces; f < faces + NFACE; f++) if (f->nif && f->state == F_OK) { int v = (t > f->rest) * 2 + !f->wifi; if (v > top) { top = v; best = f; } }
    return best;
}
static int call(struct face *f) {
    u32 ip[4] = { WARD_IP }, xid = f->xid; int n = WARD_IP ? 1 : dns_ask(f, WARD_HOST, ip, 4); struct tcp_conn *c = 0; struct tls_conn *t; int r;
    if (n <= 0) { line_why = n ? "nobody knows where the ward is" : "there's no internet behind this network"; return 0; }
    for (int i = 0; i < n && !c && face_alive(f, xid); i++) c = tcp_open(f, ip[i], WARD_PORT, 6000);
    if (!c) { line_why = "the ward doesn't pick up"; return 0; }
    if (!(t = tls_start(c, WARD_HOST, 15000))) { line_why = tls_why; tcp_close(c); return 0; }
    if ((r = hello(t))) { if (r == -1 && !*line_why) line_why = "the ward hung up"; tls_close(t); return r; }
    f->flops = 0; line_why = ""; ih = it = oh = ot = 0; up = ++gen; line_state = L_UP;
    r = talk(t, f, xid); up = 0; tls_close(t);
    return 1 + r;
}
static void run(void *a) {
    (void)a; u64 nap = 2;
    for (int i = 0; roots[i][0]; i++) x509_add_root(roots[i][0], (u32)(roots[i][1] - roots[i][0]));
    for (;;) {
        struct face *f = way_out();
        if (!f) { line_state = L_NONET; sleep_for(100000000); nap = 2; continue; }
        line_state = L_CALLING; line_why = "";
        int r = call(f);
        if (r == 2) { line_state = L_REST; wake = 0; while (!wake) sleep_on(&wq, now_ns() + 3600 * SEC); nap = 2; continue; }
        if (r == 3) { line_state = L_CLOSED; line_why = "the ward knows another build of BoltMedic"; sleep_for(3600 * SEC); continue; }
        if (r == 1) { nap = 2; line_state = L_AGAIN; sleep_for(SEC); continue; }
        if (r == -2) { line_state = L_CLOSED; sleep_for(120 * SEC); continue; }
        line_state = L_AGAIN; kprintf("[line] %s: %s\n", f->nif ? f->nif->name : "?", line_why);
        f->rest = now_ns() + 60 * SEC; if (++f->flops > 1) nap = MIN(nap * 2, 30ull);
        struct face *g = way_out(); if (g && g != f && now_ns() > g->rest) nap = 0;
        sleep_for(nap * SEC + 1000000); if (!nap) nap = 2;
    }
}
void line_start(void) { task_new_kernel(run, 0, "line"); }
