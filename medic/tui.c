// The screen you work at: hearts, whoever's in surgery, and a command line.
#include "medic.h"
#include "keyboard.h"
#include "string.h"
#include "kprintf.h"
#include "io.h"
#include <stdarg.h>
#include <stdio.h>

#define LINES 128
#define LEFT  3
#define LW    (COLS - LEFT * 2)
#define LOG_Y 15
#define LOG_H 32

int tui_skip;
static int in_intro = 1;

static struct { char t[LW + 1]; uint8_t c; } lines[LINES];
static int nlines, scroll;

static char    input[120], old[8][120];
static int     ilen, nold, back;
static uint64_t last_ekg;
static const char *secret; static void (*secret_to)(const char *);

// ---- the log
void say(uint8_t colour, const char *f, ...) {
    static char b[REP_MAX + 256];
    va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
    kprintf("| %s\n", b[0] < 32 && b[0] ? b + 1 : b);
    int n = (int)strlen(b);
    for (int at = 0, first = 1; at < n || first; first = 0) {
        int k = n - at > LW ? LW : n - at, pad = first ? 0 : 4;
        if (k > LW - pad) k = LW - pad;
        int i = nlines++ % LINES;
        memset(lines[i].t, ' ', (size_t)pad);
        for (int j = 0; j < k; j++) {
            char c = b[at + j];
            lines[i].t[pad + j] = c == 1 ? (char)G_SKULL : c == 2 ? (char)G_HEART : (uint8_t)c < 32 || (uint8_t)c > 126 ? '.' : c;
        }
        lines[i].t[pad + k] = 0;
        lines[i].c = colour;
        at += k;
    }
    scroll = 0;
}
void log_clear(void) { nlines = 0; scroll = 0; }

// ---- hearts
void ekg_beat(patient_t *p, int crashed) {
    static const uint8_t good[] = { 1, 2, 3, 4 }, bad[] = { 0x15, 0x15, 0x15, 0x16, 0x16, 0x15, 0x01, 0x02, 0x03, 0x04 };
    const uint8_t *s = crashed ? bad : good; int n = crashed ? 10 : 4;
    if (crashed) p->ekg_n = 0;
    if (p->ekg_n + n <= (int)sizeof p->ekg_q) { memcpy(p->ekg_q + p->ekg_n, s, (size_t)n); p->ekg_n += n; }
}

static void hearts(void) {
    uint64_t t = ms();
    if (t - last_ekg < 70) return;
    last_ekg = t;
    for (int i = 0; i < MAX_PATIENTS; i++) {
        patient_t *p = &patients[i];
        if (!p->used) continue;
        memmove(p->ekg, p->ekg + 1, sizeof p->ekg - 1);
        uint8_t g = 0;
        if (p->ekg_n) { g = p->ekg_q[0]; memmove(p->ekg_q, p->ekg_q + 1, (size_t)--p->ekg_n); }
        p->ekg[sizeof p->ekg - 1] = g;
    }
}

// ---- what's on it
#define ON(c) ATTR(c, K_BLACK)

static void header(void) {
    int x = scr_text(LEFT, 1, ON(K_GOLD), "bolt");
    scr_text(x, 1, ON(K_WHITE), "medic");
    char b[80];
    uint64_t s = ms() / 1000;
    int n = snprintf(b, sizeof b, "%s   up %lu:%02lu:%02lu", brain_linked ? "surgeon on the line" : wire_up() ? "surgeon away" : net_note ? net_note() : "offline",
                     (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    scr_text(COLS - LEFT - n, 1, ON(K_DIM), "%s", b);
}

static void beds(void) {
    for (int i = 0; i < MAX_PATIENTS; i++) {
        patient_t *p = &patients[i];
        int y = 4 + i;
        if (!p->used) continue;
        scr_text(LEFT, y, ON(K_WHITE), "%s", p->name);
        for (int k = 0; k < 40; k++) {
            uint8_t g = p->ekg[k];
            scr_put(LEFT + 11 + k, y, (uint8_t)(G_EKG + (g & 7)), ON(g & 0x10 ? K_RED : p->in_surgery ? K_AMBER : g ? K_GREEN : K_MOSS));
        }
        scr_text(LEFT + 54, y, ON(p->in_surgery ? K_AMBER : K_DIM), "%s", p->in_surgery ? "surgery" : p->fixes ? "healed" : "ok");
    }
}

static void table(void) {
    int x = 74, y = 4, i = 0, of = 1;
    case_t *c = case_on_table();
    for (int k = 0; !c && k < MAX_CASES; k++)                   // or the last one, for a while
        if (cases[k].state > C_TRIAL && ms() - cases[k].closed < 15000) c = &cases[k];
    if (!c) return;
    for (int k = 0; k < MAX_CASES && c->state > C_TRIAL; k++)
        if (cases[k].state > C_TRIAL && cases[k].id > c->id) c = &cases[k];
    uint64_t took = (c->closed ? c->closed : ms()) - c->opened;
    x = scr_text(x, y, ON(K_WHITE), "%s", c->pt->name);
    scr_text(x + 2, y, ON(c->state == C_CURED ? K_LIME : K_AMBER), "%s", c->state == C_CURED ? "is healed" :
             c->state == C_LOST ? "lives, but isn't healed" : c->state == C_TRIAL ? "is trying a fix" : "is waiting for a fix");
    scr_text(COLS - LEFT - 8, y, ON(K_DIM), "%5lu.%lus", (unsigned long)(took / 1000), (unsigned long)(took % 1000 / 100));
    x = 74;
    scr_text(x, y + 1, ON(K_RED), "%.50s", c->title);
    y += 3;
    for (int k = c->tries > 4 ? c->tries - 4 : 0; k < c->tries && k < 8; k++, y++) {
        int ok = c->fix[k].ok;
        scr_put(x, y, ok > 0 ? G_OK : ok ? G_NO : G_ARROW, ON(ok > 0 ? K_LIME : ok ? K_RED : K_WHITE));
        scr_text(x + 2, y, ON(ok > 0 ? K_LIME : ok ? K_GREY : K_WHITE), "%.48s", c->fix[k].why);
    }
    int s = c->state == C_TRIAL ? trial_view(&i, &of) : -1;
    if (s < 0) return;
    static const char *const stage[] = { "same request", "good requests", "mutations", "going live" };
    scr_text(x + 2, y, ON(K_DIM), "%s", stage[s]);
    for (int b = 0; s == 2 && b < 32; b++) scr_put(x + 18 + b, y, G_LOW, ON(b < i * 32 / of ? K_LIME : K_MOSS));
}

// A plain command line: the prompt follows the text, and the text scrolls up.
static void console(void) {
    int h = LOG_H - 1, first = nlines - h - scroll, y = LOG_Y;
    if (first < nlines - LINES) first = nlines - LINES;
    if (first < 0) first = 0;
    for (int i = 0; i < h && first + i < nlines; i++, y++)
        for (int x = 0; lines[(first + i) % LINES].t[x]; x++)
            scr_put(LEFT + x, y, (uint8_t)lines[(first + i) % LINES].t[x], ON(lines[(first + i) % LINES].c));
    if (scroll) return;
    scr_put(LEFT, y, '>', ON(K_GOLD));
    int x = LEFT + 2;
    if (secret) { x = scr_text(x, y, ON(K_GOLD), "%s: ", secret); for (int i = 0; i < ilen; i++) scr_put(x++, y, G_DOT, ON(K_WHITE)); }
    else x = scr_text(x, y, ON(K_WHITE), "%s", input);
    if (ms() / 400 % 2) scr_put(x, y, G_FULL, ON(K_GREEN));
}

void tui_init(void) { in_intro = 0; }

void tui_frame(void) {
    hearts();
    scr_fill(0, 0, COLS, ROWS, ' ', ON(K_GREEN));
    header(); beds(); table(); console();
    scr_show();
}

// ---- typing
void tui_secret(const char *what, void (*done)(const char *)) { secret = what; secret_to = done; ilen = 0; input[0] = 0; }
static void secret_key(int c) {
    if (c == '\r' || c == '\n' || c == 27) {
        char l[120]; strcpy(l, input); memset(input, 0, sizeof input); ilen = 0; secret = 0;
        if (c != 27) secret_to(l); else say(K_GREY, "Never mind, then.");
        memset(l, 0, sizeof l); __asm__ volatile("" :: "r"(l) : "memory");
    }
    else if ((c == '\b' || c == 0x7F) && ilen) input[--ilen] = 0;
    else if (c >= 32 && c < 127 && ilen < 64) { input[ilen++] = (char)c; input[ilen] = 0; }
}
void tui_key(int c) {
    if (in_intro) { tui_skip = 1; return; }
    if (secret) { secret_key(c); return; }
    switch (c) {
    case '\r': case '\n': {
        if (!ilen) return;
        char l[120]; strcpy(l, input);
        if (!nold || strcmp(old[(nold - 1) % 8], l)) strcpy(old[nold++ % 8], l);
        back = 0; ilen = 0; input[0] = 0;
        say(K_WHITE, "> %s", l);
        shell_line(l);
        return;
    }
    case '\b': case 0x7F: if (ilen) input[--ilen] = 0; return;
    case KEY_UP:   if (back < nold && back < 8) { back++; strcpy(input, old[(nold - back) % 8]); ilen = (int)strlen(input); } return;
    case KEY_DOWN: if (back) back--; strcpy(input, back ? old[(nold - back) % 8] : ""); ilen = (int)strlen(input); return;
    case KEY_PGUP: if (scroll < LINES - LOG_H && scroll < nlines - LOG_H) scroll += 8; return;
    case KEY_PGDN: scroll = scroll > 8 ? scroll - 8 : 0; return;
    case '\t': {
        char *w = strrchr(input, ' '); w = w ? w + 1 : input;
        for (int i = 0; *w && i < MAX_PATIENTS; i++)
            if (patients[i].used && !strncmp(patients[i].name, w, strlen(w))) { strcpy(w, patients[i].name); ilen = (int)strlen(input); break; }
        return;
    }
    }
    if (c < 32 || c > 126 || ilen >= (int)sizeof input - 1) return;
    input[ilen++] = (char)c; input[ilen] = 0;
}
