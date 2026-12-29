// What you can type.
#include "medic.h"
#include "string.h"
#include <stdio.h>
#include <stdlib.h>

static char *cut(char **p) {
    char *s = *p;
    while (*s == ' ') s++;
    char *e = s;
    while (*e && *e != ' ') e++;
    *p = *e ? e + 1 : e;
    *e = 0;
    while (**p == ' ') (*p)++;
    return s;
}

static case_t *pick(const char *arg) {
    case_t *c = 0;
    if (*arg >= '0' && *arg <= '9') return case_find(atoi(arg));
    for (int i = 0; i < MAX_CASES; i++)
        if (cases[i].state && (!*arg || !strcmp(cases[i].pt->name, arg)) && (!c || cases[i].id > c->id)) c = &cases[i];
    return c;
}

static void help(void) {
    static const char *const t[][2] = {
        { "kill santa",       "send the request that crashes it" },
        { "storm",            "kill everybody at once" },
        { "santa COUNT",      "talk to a patient; just its name lists what to say" },
        { "chart  autopsy",   "the last crash, and what it left behind" },
        { "status  rx",       "how things are, and which fixes are in" },
        { "stress 100",       "kill everybody 100 times and count the pages" },
        { "matrix  clear  about", "" },
    };
    if (net_shell) say(K_GREEN, "  %-22s%s", "wifi  net", "get on a network, and see how that's going");
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) say(K_GREEN, "  %-22s%s", t[i][0], t[i][1]);
}

static int kill(patient_t *p) {
    if (!p->lethal.len) { say(K_GREY, "Nobody has told me what kills %s. Find out: %s SOMETHING", p->name, p->name); return 0; }
    say(K_DIM, "%s <- %s", p->name, p->lethal.b);
    return patient_ask(p, p->lethal.b, p->lethal.len, 0, 0);
}

static void autopsy(case_t *c) {
    life_t *b = c->body;
    say(K_WHITE, "case %d: %u pages, stopped at 0x%lx. The stack as it was:", c->id, space_pages(b->cr3), (unsigned long)b->regs.rip);
    uint64_t at = b->regs.rsp & ~15ull;
    for (int r = 0; r < 12; r++, at += 16) {
        uint8_t m[16]; char hex[64], txt[17]; int k = 0;
        if (space_read(b->cr3, at, m, 16) != 0) { say(K_RED, "  %08lx  nothing here", (unsigned long)at); break; }
        for (int i = 0; i < 16; i++) {
            k += snprintf(hex + k, sizeof hex - (size_t)k, "%02x ", m[i]);
            txt[i] = m[i] >= 32 && m[i] < 127 ? (char)m[i] : '.';
        }
        txt[16] = 0;
        say(K_GREY, "  %08lx  %s %s", (unsigned long)at, hex, txt);
    }
}

void shell_line(char *line) {
    char *rest = line, *cmd = cut(&rest);
    patient_t *p = patient_find(cmd);
    if (!strcmp(cmd, "poke")) { cmd = cut(&rest); p = patient_find(cmd); if (!p) { say(K_ROSE, "There's no %s here.", cmd); return; } }
    if (p) {
        if (!*rest) { for (int i = 0; i < p->nsample; i++) say(K_GREEN, "  %s %s", p->name, p->sample[i].b); return; }
        if (!patient_ask(p, rest, (uint32_t)strlen(rest), 0, 0)) say(K_AMBER, "Too many questions at once.");
    }
    else if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) help();
    else if (!strcmp(cmd, "kill")) {
        if (!(p = patient_find(cut(&rest)))) say(K_ROSE, "Kill who? Try: kill santa"); else kill(p);
    }
    else if (!strcmp(cmd, "storm")) { for (int i = 0; i < MAX_PATIENTS; i++) if (patients[i].used && patients[i].lethal.len) kill(&patients[i]); }
    else if (!strcmp(cmd, "patients")) {
        for (int i = 0; i < MAX_PATIENTS; i++)
            if (patients[i].used) say(K_GREEN, "  %-10s %u pages   try: %s %s", patients[i].name, space_pages(patients[i].live->cr3),
                                      patients[i].name, patients[i].nsample ? patients[i].sample[0].b : "");
    }
    else if (!strcmp(cmd, "chart") || !strcmp(cmd, "autopsy")) {
        case_t *c = pick(cut(&rest));
        if (!c) say(K_GREY, "Nobody has died yet. Try: kill santa");
        else if (cmd[0] == 'c') chart_print(c); else autopsy(c);
    }
    else if (!strcmp(cmd, "rx")) {
        int n = 0;
        for (int i = 0; i < MAX_CASES; i++)
            if (cases[i].state == C_CURED) { say(K_LIME, "  %-10s case %d, fix %d of %d: no more \"%s\"", cases[i].pt->name, cases[i].id, cases[i].tries, cases[i].tries, cases[i].title); n++; }
        if (!n) say(K_GREY, "Nobody has needed one yet.");
    }
    else if (!strcmp(cmd, "status")) {
        say(K_GREEN, "  %u answers, %u crashes, 0 restarts, %u cured", total_served, total_crashes, total_cured);
        say(K_GREEN, "  %lu KB free, %d lives in use, surgeon %s, up %lu ms", (unsigned long)(pages_free() * 4), lives_used(),
            brain_linked ? "on the line" : wire_up() ? "away" : net_hope && net_hope() ? "on call" : "unreachable", (unsigned long)ms());
    }
    else if (!strcmp(cmd, "stress")) { int n = atoi(cut(&rest)); stress(n < 1 ? 10 : n > 2000 ? 2000 : n); }
    else if (!strcmp(cmd, "admit")) say(K_GREEN, wire_up() ? "Paste your C under the screen." : "Only on the web page.");
    else if (!strcmp(cmd, "matrix")) rain(6000);
    else if (!strcmp(cmd, "clear")) log_clear();
    else if (!strcmp(cmd, "about")) {
        say(K_WHITE, "BoltMedic %s, on boltkernel.", MEDIC_VERSION);
        say(K_GREEN, "A program is cloned before every request. When one kills it, the clone takes over.");
        say(K_GREEN, "An agent writes the fix, 2000 broken requests test it, and it goes in while the program runs.");
    }
    else if (net_shell && net_shell(cmd, rest)) { }
    else say(K_ROSE, "I don't know \"%s\". Try help.", cmd);
}
