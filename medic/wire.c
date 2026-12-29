// The line to the ward: COM2, framed as  B0 17 type len24 payload.
// No COM2, no ward: everything else still works.
#include "medic.h"
#include "io.h"
#include "string.h"
#include <stdarg.h>

#define COM2 0x2F8
#define RING (1u << 16)
#define RXMAX (128 * 1024)

static uint8_t ring[RING];
static volatile uint32_t rh, rt;
static int port, up;

static void on_wire(struct registers *r) {
    (void)r;
    while (inb(COM2 + 5) & 1) {
        if (rt - rh >= RING) return;                    // full: leave it in the chip
        ring[rt++ % RING] = inb(COM2);
    }
}

void wire_init(void) {
    outb(COM2 + 7, 0x5A);
    if (inb(COM2 + 7) != 0x5A) return;
    outb(COM2 + 1, 0); outb(COM2 + 3, 0x80); outb(COM2, 1); outb(COM2 + 1, 0);
    outb(COM2 + 3, 3); outb(COM2 + 2, 0xC7); outb(COM2 + 4, 0x0B);
    irq_install(3, on_wire);
    outb(COM2 + 1, 1);
    port = 1;
}
int wire_up(void) { return up; }

static void out(uint8_t c) {
    for (int i = 0; i < 1000000 && !(inb(COM2 + 5) & 0x20); i++) { }
    outb(COM2, c);
}

void wire_send(char type, const void *b, uint32_t n) {
    if (!up) return;
    const uint8_t *p = b;
    out(0xB0); out(0x17); out((uint8_t)type);
    out((uint8_t)n); out((uint8_t)(n >> 8)); out((uint8_t)(n >> 16));
    while (n--) out(*p++);
}

// ---- a printf that knows JSON strings
static char js[24 * 1024];
static uint32_t jn;
static void jc(char c) { if (jn < sizeof js) js[jn++] = c; }
static void jnum(uint64_t v, unsigned base) {
    char t[24]; int i = 0;
    do t[i++] = "0123456789abcdef"[v % base]; while (v /= base);
    while (i) jc(t[--i]);
}
static void jesc(const char *s, uint32_t n) {
    jc('"');
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c == '"' || c == '\\') { jc('\\'); jc((char)c); }
        else if (c >= 32 && c < 127) jc((char)c);
        else { jc('\\'); jc('u'); jc('0'); jc('0'); jc("0123456789abcdef"[c >> 4]); jc("0123456789abcdef"[c & 15]); }
    }
    jc('"');
}
void wire_json(char type, const char *f, ...) {
    va_list ap; va_start(ap, f);
    jn = 0;
    for (; *f; f++) {
        if (*f != '%') { jc(*f); continue; }
        switch (*++f) {
        case 's': { const char *s = va_arg(ap, const char *); while (*s) jc(*s++); break; }
        case 'J': { const char *s = va_arg(ap, const char *); jesc(s, (uint32_t)strlen(s)); break; }
        case 'B': { const char *s = va_arg(ap, const char *); jesc(s, va_arg(ap, uint32_t)); break; }
        case 'd': { int v = va_arg(ap, int); if (v < 0) { jc('-'); v = -v; } jnum((uint64_t)v, 10); break; }
        case 'u': jnum(va_arg(ap, uint64_t), 10); break;
        case 'x': jc('"'); jc('0'); jc('x'); jnum(va_arg(ap, uint64_t), 16); jc('"'); break;
        default: jc(*f);
        }
    }
    va_end(ap);
    wire_send(type, js, jn);
}

// ---- what comes in
static uint8_t  rx[RXMAX];
static uint32_t rn, need;
static uint8_t  head[6];
static int      hn;

static uint32_t le32(const uint8_t *b) { uint32_t v; memcpy(&v, b, 4); return v; }

static void frame(char type, uint8_t *b, uint32_t n) {
    static char line[256];
    if (!up) {                                          // not a word until somebody listens
        up = 1;
        uint64_t c, f, p;                               // even the browser's font comes from here
        scr_where(&c, &f, &p);
        wire_json('H', "{\"version\":%J,\"cols\":%d,\"rows\":%d,\"cells\":%u,\"font\":%u,\"palette\":%u}",
                  MEDIC_VERSION, COLS, ROWS, c, f, p);
    }
    switch (type) {
    case 'K':
        for (uint32_t i = 0; i < n; i++) tui_key(b[i]);
        break;
    case 'R': {                                         // id, name 0, request
        if (n < 6) return;
        uint32_t id = le32(b), k = 4;
        while (k < n && b[k]) k++;
        if (k == n) return;
        patient_t *p = patient_find((char *)b + 4);
        if (!p || !patient_ask(p, (char *)b + k + 1, n - k - 1, id, 0))
            wire_json('L', "{\"id\":%u,\"status\":%d,\"reply\":%J}", (uint64_t)id, p ? 503 : 404,
                      p ? "Too many people are asking at once." : "There's no such patient.");
        break;
    }
    case 'P': {                                         // case, label 0, patch
        if (n < 6) return;
        uint32_t k = 4;
        while (k < n && b[k]) k++;
        if (k == n) return;
        case_try((int)le32(b), b + k + 1, n - k - 1, (char *)b + 4, 1);
        break;
    }
    case 'M': {                                         // case, address, length
        if (n < 16) return;
        case_t *c = case_find((int)le32(b));
        uint64_t at; memcpy(&at, b + 4, 8);
        uint32_t len = le32(b + 12) > 256 ? 256 : le32(b + 12);
        static uint8_t m[256]; static char hex[513];
        int ok = c && c->body && space_read(c->body->cr3, at, m, len) == 0;
        for (uint32_t i = 0; ok && i < len; i++) {
            hex[i * 2] = "0123456789abcdef"[m[i] >> 4]; hex[i * 2 + 1] = "0123456789abcdef"[m[i] & 15];
        }
        hex[ok ? len * 2 : 0] = 0;
        wire_json('M', "{\"case\":%d,\"at\":%x,\"ok\":%s,\"hex\":%J}", (int)le32(b), at, ok ? "true" : "false", hex);
        break;
    }
    case 'T': {                                         // colour, text
        if (n < 2) return;
        uint32_t k = n - 1 < sizeof line - 1 ? n - 1 : sizeof line - 1;
        for (uint32_t i = 0; i < k; i++) line[i] = b[i + 1] >= 32 && b[i + 1] < 127 ? (char)b[i + 1] : ' ';
        line[k] = 0;
        say(b[0] & 15, "%s", line);
        break;
    }
    case 'B': brain_linked = n ? b[0] : 0; break;
    case 'G': {                                         // the brain gives up on a case
        if (n < 4) return;
        case_t *c = case_find((int)le32(b));
        if (c && c->state == C_WAITING) case_last_resort(c, "the surgeon ran out of ideas");
        break;
    }
    case 'A': {                                         // name 0, ELF
        uint32_t k = 0;
        while (k < n && b[k]) k++;
        if (k == n || !k) return;
        patient_t *p = patient_admit((char *)b, b + k + 1, n - k - 1, 0);
        wire_json('A', "{\"ok\":%s,\"name\":%J}", p ? "true" : "false", (char *)b);
        break;
    }
    case 'S': scr_blind = n && b[0]; break;             // hello, and whether to bother with the monitor
    }
}

void wire_poll(void) {
    if (!port) return;
    while (rh != rt) {
        uint8_t c = ring[rh++ % RING];
        if (rt - rh == RING - 1) { cli(); on_wire(0); sti(); }     // room again
        if (hn < 6) {
            if ((hn == 0 && c != 0xB0) || (hn == 1 && c != 0x17)) { hn = 0; continue; }
            head[hn++] = c;
            if (hn < 6) continue;
            need = head[3] | (uint32_t)head[4] << 8 | (uint32_t)head[5] << 16;
            rn = 0;
            if (need > RXMAX - 1) { hn = 0; continue; }
        } else rx[rn++] = c;
        if (rn == need) { hn = 0; rx[rn] = 0; frame((char)head[2], rx, need); }
    }
}
