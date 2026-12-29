// Patients and what happens to them.
//
// Every request starts with a clone, the spare life. If the request turns out
// deadly, the spare takes the patient's place and the body goes on the table.
// A fix has to survive the trials below before it touches anything alive.
#include "medic.h"
#include "io.h"
#include "elf.h"
#include "pmm.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include <stdio.h>

#define HANG_MS      250
#define MUTANTS      2000
#define CASE_LIMIT   90000              // ms until a case is lost
#define NO_SURGEON   2500               // ms to wait when nobody's on the line
#define TURN_US      9000               // how long a turn at the trials takes

patient_t patients[MAX_PATIENTS];
case_t    cases[MAX_CASES];
uint32_t  total_crashes, total_served, total_cured;
int       brain_linked;
static int next_case = 1;

static struct { int used; patient_t *p; uint32_t id; req_t r; } queue[16];

typedef struct { const char *name; const uint8_t *a, *b; } blob_t;
extern const blob_t builtin_patients[], builtin_rx[];

uint32_t hash(const void *b, uint32_t n) {
    uint32_t h = 2166136261u;
    for (const uint8_t *p = b; n--; p++) h = (h ^ *p) * 16777619u;
    return h;
}

static void rset(req_t *r, const char *b, uint32_t n) {
    if (n > REQ_MAX - 1) n = REQ_MAX - 1;
    memcpy(r->b, b, n); r->b[n] = 0; r->len = (uint16_t)n;
}

// ---- admission
static uint64_t symbol(patient_t *p, const char *want) {
    const Elf64_Ehdr *h = (const Elf64_Ehdr *)p->elf;
    if (!h->e_shoff || h->e_shoff + (uint64_t)h->e_shnum * sizeof(Elf64_Shdr) > p->elf_len) return 0;
    const Elf64_Shdr *s = (const Elf64_Shdr *)(p->elf + h->e_shoff);
    for (int i = 0; i < h->e_shnum; i++) {
        if (s[i].sh_type != SHT_SYMTAB || s[i].sh_link >= h->e_shnum) continue;
        const Elf64_Shdr *t = &s[s[i].sh_link];
        if (s[i].sh_offset + s[i].sh_size > p->elf_len || t->sh_offset + t->sh_size > p->elf_len || !t->sh_size ||
            p->elf[t->sh_offset + t->sh_size - 1]) return 0;
        const Elf64_Sym *y = (const Elf64_Sym *)(p->elf + s[i].sh_offset);
        for (uint64_t k = 0; k < s[i].sh_size / sizeof *y; k++)
            if (y[k].st_name < t->sh_size && !strcmp((const char *)p->elf + t->sh_offset + y[k].st_name, want))
                return y[k].st_value;
    }
    return 0;
}

static int user_string(life_t *l, uint64_t at, req_t *r) {
    uint32_t n = 0;
    while (n < REQ_MAX - 1 && space_read(l->cr3, at + n, &r->b[n], 1) == 0 && r->b[n]) n++;
    r->b[n] = 0; r->len = (uint16_t)n;
    return n > 0;
}

patient_t *patient_find(const char *name) {
    for (int i = 0; i < MAX_PATIENTS; i++)
        if (patients[i].used && !strcmp(patients[i].name, name)) return &patients[i];
    return 0;
}

static void discharge(patient_t *p) {
    for (int i = 0; i < 16; i++) if (queue[i].p == p) queue[i].used = 0;
    for (int i = 0; i < MAX_CASES; i++)
        if (cases[i].pt == p && cases[i].state) {
            life_drop(cases[i].before); life_drop(cases[i].body);
            memset(&cases[i], 0, sizeof cases[i]);
        }
    life_drop(p->live); life_drop(p->spare);
    if (!p->builtin && p->elf) pmm_free_contig(V2P_DIRECT((void *)p->elf), (p->elf_len + 4095) / 4096);
    memset(p, 0, sizeof *p);
}

static int trial_on(patient_t *p);

patient_t *patient_admit(const char *name, const uint8_t *elf, uint32_t len, int builtin) {
    patient_t *p = patient_find(name);
    if (p && (p->builtin || trial_on(p))) return 0;
    if (p) discharge(p);
    for (int i = builtin ? 0 : MAX_PATIENTS - 1; !p && i < MAX_PATIENTS; i++)
        if (!patients[i].used || (!builtin && !patients[i].builtin && !trial_on(&patients[i]))) p = &patients[i];
    if (!p) return 0;
    if (p->used) discharge(p);
    memset(p, 0, sizeof *p);
    if (!builtin) {
        uint64_t at = pmm_alloc_contig((len + 4095) / 4096);
        if (!at) return 0;
        memcpy(P2V(at), elf, len);
        elf = P2V(at);
    }
    p->used = 1; p->builtin = builtin; p->elf = elf; p->elf_len = len;
    snprintf(p->name, sizeof p->name, "%s", name);
    p->live = life_born(elf, len);
    int r = 0;
    for (int ms = 0; p->live && ms < HANG_MS && (r = life_run(p->live, 5)) == W_SLICE; ms += 5) { }
    if (r != W_IDLE) {
        say(K_RED, "%s died in setup(). There's no earlier moment to go back to.", name);
        discharge(p);
        return 0;
    }
    uint64_t at = symbol(p, "bolt_pulse"), s = 0;
    while (at && p->nsample < 8 && space_read(p->live->cr3, at, &s, 8) == 0 && s) {
        if (!user_string(p->live, s, &p->sample[p->nsample])) break;
        p->nsample++; at += 8;
    }
    at = symbol(p, "bolt_lethal");
    if (at && space_read(p->live->cr3, at, &s, 8) == 0 && s) user_string(p->live, s, &p->lethal);
    p->own = symbol(p, "bolt_rt_end");
    p->next_beat = ms() + 300 + (uint64_t)(p - patients) * 130;
    return p;
}

void cases_init(void) {
    for (const blob_t *b = builtin_patients; b->name; b++)
        if (!patient_admit(b->name, b->a, (uint32_t)(b->b - b->a), 1)) kprintf("%s didn't make it in\n", b->name);
}

// ---- requests
int patient_ask(patient_t *p, const char *req, uint32_t len, uint32_t id, int self) {
    if (self) {
        if (p->busy) return 0;
        rset(&p->now, req, len);
        p->now_id = 0; p->now_self = 1;
        p->busy = 2;
        return 1;
    }
    for (int i = 0; i < 16; i++)
        if (!queue[i].used) {
            queue[i].used = 1; queue[i].p = p; queue[i].id = id; rset(&queue[i].r, req, len);
            return 1;
        }
    return 0;
}

static void answer(uint32_t id, int status, const char *b, uint32_t n) {
    if (id) wire_json('L', "{\"id\":%u,\"status\":%d,\"reply\":%B}", (uint64_t)id, status, b, n);
}

static void sorry(uint32_t id, int status, const char *b) { answer(id, status, b, (uint32_t)strlen(b)); }

static void remember(patient_t *p, const req_t *r) {
    for (int i = 0; i < p->ngood; i++)
        if (p->good[i].len == r->len && !memcmp(p->good[i].b, r->b, r->len)) return;
    p->good[p->good_at] = *r;
    p->good_at = (p->good_at + 1) % HISTORY;
    if (p->ngood < HISTORY) p->ngood++;
}

case_t *case_find(int id) {
    for (int i = 0; i < MAX_CASES; i++) if (cases[i].state && cases[i].id == id) return &cases[i];
    return 0;
}
static int is_open(case_t *c) { return c->state == C_WAITING || c->state == C_TRIAL; }
// The oldest open case, of one patient or of all of them.
static case_t *oldest(patient_t *p) {
    case_t *f = 0;
    for (int i = 0; i < MAX_CASES; i++)
        if (is_open(&cases[i]) && (!p || cases[i].pt == p) && (!f || cases[i].id < f->id)) f = &cases[i];
    return f;
}

static void start(patient_t *p) {
    uint32_t h = hash(p->now.b, p->now.len);
    for (int i = 0; i < p->nbad; i++)
        if (p->bad_hash[i] == h) {
            p->busy = 0; p->refused++;
            sorry(p->now_id, 500, "This request is known to be deadly, and there's no fix yet.");
            if (!p->now_self) say(K_AMBER, "%s: refused a request that already killed it once", p->name);
            return;
        }
    for (int i = 0; i < MAX_CASES; i++)
        if (is_open(&cases[i]) && cases[i].pt == p && hash(cases[i].req.b, cases[i].req.len) == h) {
            p->busy = 0;
            sorry(p->now_id, 503, "Someone just asked that, and it's in surgery because of it.");
            if (!p->now_self) say(K_AMBER, "%s is already in surgery over that one", p->name);
            return;
        }
    p->spare = life_clone(p->live);
    if (!p->spare) { p->busy = 0; sorry(p->now_id, 503, "Out of memory."); return; }
    life_ask(p->live, p->now.b, p->now.len);
    p->busy = 1;
}

static void done(patient_t *p) {
    life_t *l = p->live;
    p->busy = 0; p->served++; total_served++;
    life_drop(p->spare); p->spare = 0;
    remember(p, &p->now);
    answer(p->now_id, 200, l->rep, l->rep_len);
    ekg_beat(p, 0);
    if (!p->now_self) {
        l->rep[l->rep_len < REP_MAX ? l->rep_len : REP_MAX - 1] = 0;
        say(K_WHITE, "%s: %s", p->name, l->rep_len ? l->rep : "...");
    }
}

static void where(patient_t *p, const struct swap *sw, int nsw, uint64_t rip, char *out, uint32_t cap) {
    if (rip >= 0x10000000) {                                    // patched code goes by its old name
        const struct swap *best = 0;
        for (int i = 0; i < nsw; i++) if (sw[i].to <= rip && (!best || sw[i].to > best->to)) best = &sw[i];
        if (best) rip = best->from;
    }
    if (!elf_symbolize(p->elf, p->elf_len, rip, out, cap)) snprintf(out, cap, "?");
}

// Return addresses, following the saved frame pointers in the body.
static int backtrace(life_t *l, uint64_t *out, int max) {
    int n = 0;
    uint64_t bp = l->regs.rbp, f[2];
    out[n++] = l->regs.rip;
    if (l->fault == 14 && l->regs.rip == l->fault_addr) {       // jumped into nowhere
        if (space_read(l->cr3, l->regs.rsp, f, 8) == 0) out[n++] = f[0];
    }
    while (n < max && space_read(l->cr3, bp, f, 16) == 0) {
        if (f[1] < 0x100000 || f[1] > 0x18000000) break;
        out[n++] = f[1];
        if (f[0] <= bp) break;
        bp = f[0];
    }
    return n;
}

// The innermost function that belongs to the patient, not to the runtime.
static void blame(patient_t *p, const struct swap *sw, int nsw, life_t *body, char *out, uint32_t cap) {
    uint64_t bt[8]; int n = backtrace(body, bt, 8);
    out[0] = 0;
    for (int i = 0; i < n; i++)
        if (bt[i] - !!i >= p->own) { where(p, sw, nsw, bt[i] - !!i, out, cap); break; }
    for (char *s = out; *s; s++) if (*s == '+') *s = 0;
}

static void crash(patient_t *p) {
    life_t *body = p->live;
    p->live = life_clone(p->spare);
    if (!p->live) { p->live = p->spare; p->spare = 0; }
    p->takeover_us = us_since(fault_tsc);
    p->busy = 0; p->crashes++; total_crashes++;
    ekg_beat(p, 1);

    char at[64];
    blame(p, p->swaps, p->nswap, body, at, sizeof at);

    case_t *c = 0;
    for (int i = 0; i < MAX_CASES; i++) {
        if (!cases[i].state) { c = &cases[i]; break; }
        if (!is_open(&cases[i]) && (!c || cases[i].id < c->id)) c = &cases[i];
    }
    char title[96];
    snprintf(title, sizeof title, at[0] ? "%s in %s()" : "%s", fault_name(body->fault), at);
    say(K_RED, "%s crashed: %s", p->name, title);
    say(K_GREEN, "%s is back after %lu us, nothing forgotten", p->name, (unsigned long)p->takeover_us);
    if (!c || !p->spare) {
        sorry(p->now_id, 503, "The ward is full.");
        life_drop(body); life_drop(p->spare); p->spare = 0;
        return;
    }
    if (c->state) { life_drop(c->before); life_drop(c->body); }
    memset(c, 0, sizeof *c);
    c->state = C_WAITING; c->id = next_case++; c->pt = p;
    c->before = p->spare; p->spare = 0;
    c->body = body; c->req = p->now; c->ask_id = p->now_id;
    c->opened = ms();
    strcpy(c->title, title);
    p->in_surgery++;
}

static void send_chart(case_t *c) {
    static char frames[2048], good[1024];
    int g = 0;
    good[0] = 0;
    for (int i = 0; i < c->pt->ngood && i < 8; i++) {           // plain ones only, they go out as they are
        const req_t *q = &c->pt->good[i];
        int plain = q->len < 90;
        for (int j = 0; j < q->len; j++) if (q->b[j] < 32 || q->b[j] > 126 || q->b[j] == '"' || q->b[j] == '\\') plain = 0;
        if (plain) g += snprintf(good + g, sizeof good - (size_t)g, "%s\"%s\"", g ? "," : "", q->b);
    }
    life_t *b = c->body; struct registers *r = &b->regs;
    uint64_t bt[24]; int n = backtrace(b, bt, 24), k = 0;
    for (int i = 0; i < n && k < (int)sizeof frames - 160; i++) {
        char at[64]; where(c->pt, c->pt->swaps, c->pt->nswap, bt[i] - !!i, at, sizeof at);
        k += snprintf(frames + k, sizeof frames - (size_t)k, "%s{\"at\":\"0x%lx\",\"in\":\"%s\"}", i ? "," : "", (unsigned long)bt[i], at);
    }
    wire_json('C', "{\"case\":%d,\"patient\":%J,\"builtin\":%s,\"fault\":%J,\"words\":%J,\"address\":%x,\"write\":%s,"
              "\"request\":%B,\"rip\":%x,\"rsp\":%x,\"rbp\":%x,\"rax\":%x,\"rbx\":%x,\"rcx\":%x,\"rdx\":%x,\"rsi\":%x,\"rdi\":%x,"
              "\"served\":%u,\"takeover_us\":%u,\"frames\":[%s],\"good\":[%s]}",
              c->id, c->pt->name, c->pt->builtin ? "true" : "false", fault_name(b->fault), b->words, b->fault_addr,
              b->fault_err & 2 ? "true" : "false", c->req.b, (uint32_t)c->req.len,
              r->rip, r->rsp, r->rbp, r->rax, r->rbx, r->rcx, r->rdx, r->rsi, r->rdi,
              (uint64_t)c->pt->served, c->pt->takeover_us, frames, good);
    c->sent = 1;
}

static void close_case(case_t *c, int state) {
    c->state = state; c->closed = ms();
    c->pt->in_surgery--;
}

void case_give_up(case_t *c, const char *why_) {
    patient_t *p = c->pt;
    close_case(c, C_LOST);
    if (p->nbad < 16) p->bad_hash[p->nbad++] = hash(c->req.b, c->req.len);
    sorry(c->ask_id, 500, "No fix this time. The patient lives, but it won't take that request again.");
    say(K_AMBER, "%s. %s lives on and refuses that request", why_, p->name);
    wire_json('X', "{\"case\":%d,\"cured\":false}", c->id);
}

static int table_taken(void);

void case_last_resort(case_t *c, const char *why_) {
    if (table_taken()) { c->hopeless = why_; return; }
    const blob_t *b = builtin_rx;
    while (b->name && strcmp(b->name, c->pt->name)) b++;
    if (b->name && c->pt->builtin && !c->dosed && brain_linked != 2) {
        c->dosed = 1;
        if (case_try(c->id, b->a, (uint32_t)(b->b - b->a), "a known fix, from the pharmacy", 2) == 0) return;
    }
    case_give_up(c, why_);
}

// ---- trials
enum { T_FATAL, T_GOOD, T_MUTANT, T_LIVE };
static struct {
    case_t  *c;
    int      stage, i, second, asked, dirty;    // dirty: this clone has heard odd bytes
    patch_t  rx;
    life_t  *master;                    // the moment before, already patched
    life_t  *a, *b;                     // a: with the fix, b: without
    req_t    m;
    uint64_t rng;
    int      ngood, changed, compared;
    char     label[72];
    uint64_t began;
} tr;

static int trial_on(patient_t *p) { return tr.c && tr.c->pt == p; }
static int table_taken(void) { return tr.c != 0; }
case_t *case_on_table(void) { return tr.c ? tr.c : oldest(0); }

static uint32_t rnd(uint32_t n) {
    tr.rng ^= tr.rng << 13; tr.rng ^= tr.rng >> 7; tr.rng ^= tr.rng << 17;
    return (uint32_t)((tr.rng >> 16) % n);
}

// The request that killed it, but wrong in a new way.
static void mutate(req_t *m) {
    static const char *const odd[] = { "0", "-1", "1", "255", "-2147483648", "2147483647", "4294967296", "99999999999", "7", "24" };
    *m = tr.c->req;
    if (tr.c->pt->ngood && rnd(5) == 0) *m = tr.c->pt->good[rnd((uint32_t)tr.c->pt->ngood)];
    for (int k = 1 + (int)rnd(3); k--; ) {
        uint32_t at = m->len ? rnd(m->len) : 0;
        switch (rnd(7)) {
        case 0: if (m->len) m->b[at] = (char)(1 + rnd(255)); break;
        case 1: if (m->len) m->b[at] = (char)(32 + rnd(95)); break;
        case 2:                                             // say part of it again
        case 3: {
            uint32_t n = 1 + rnd(at < m->len ? m->len - at : 1), reps = 1 + rnd(6);
            while (reps-- && m->len + n < REQ_MAX - 1) {
                memmove(m->b + at + n, m->b + at, m->len - at);
                m->len = (uint16_t)(m->len + n);
            }
            break;
        }
        case 4: {                                           // lose some
            uint32_t n = m->len ? rnd(m->len - at) : 0;
            memmove(m->b + at, m->b + at + n, m->len - at - n);
            m->len = (uint16_t)(m->len - n);
            break;
        }
        default: {                                          // an awkward number
            uint32_t s = at;
            while (s < m->len && !(m->b[s] >= '0' && m->b[s] <= '9')) s++;
            uint32_t e = s;
            while (e < m->len && m->b[e] >= '0' && m->b[e] <= '9') e++;
            const char *o = odd[rnd(10)]; uint32_t n = (uint32_t)strlen(o);
            if (s == e || m->len - (e - s) + n >= REQ_MAX - 1) break;
            memmove(m->b + s + n, m->b + e, m->len - e);
            memcpy(m->b + s, o, n);
            m->len = (uint16_t)(m->len - (e - s) + n);
        }
        }
    }
    for (uint32_t i = 0; i < m->len; i++) if (!m->b[i]) m->b[i] = ' ';
    m->b[m->len] = 0;
}

static void trial_end(void) {
    life_drop(tr.a); life_drop(tr.b); life_drop(tr.master);
    tr.a = tr.b = tr.master = 0;
    tr.c = 0;
}

static void fail(const char *stage, const char *why_, const req_t *r) {
    case_t *c = tr.c;
    char at[64] = "";
    int f = tr.a ? tr.a->fault : 0;
    if (f) blame(c->pt, tr.rx.fun, (int)tr.rx.nfun, tr.a, at, sizeof at);
    int k = c->tries - 1 < 7 ? c->tries - 1 : 7;
    c->fix[k].ok = -1;
    snprintf(c->fix[k].why, sizeof c->fix[k].why, "%s", why_);
    say(K_GREY, "  no: %s", why_);
    wire_json('V', "{\"case\":%d,\"fix\":%d,\"ok\":false,\"stage\":%J,\"why\":%J,\"request\":%B,\"crash\":%J,\"in\":%J,"
              "\"old\":%B,\"new\":%B,\"survived\":%d}", c->id, c->tries, stage, why_, r ? r->b : "", r ? (uint32_t)r->len : 0u,
              f ? fault_name(f) : "", at, tr.b ? tr.b->rep : "", tr.b ? tr.b->rep_len : 0u,
              tr.a ? tr.a->rep : "", tr.a ? tr.a->rep_len : 0u, tr.stage == T_MUTANT ? tr.i : 0);
    c->state = C_WAITING;
    trial_end();
}

int case_try(int id, const uint8_t *blob, uint32_t n, const char *label, int source) {
    case_t *c = case_find(id);
    const char *no = !c ? "no such case" : tr.c ? "the table is taken" : c->state != C_WAITING ? "that case is closed" : 0;
    if (!no && patch_parse(&tr.rx, blob, n) != 0) no = "that isn't a patch";
    life_t *m = no ? 0 : life_clone(c->before);
    if (!no && (!m || patch_apply(m, &tr.rx) != 0)) { no = "it doesn't fit this patient"; life_drop(m); }
    if (no) {
        wire_json('V', "{\"case\":%d,\"fix\":0,\"ok\":false,\"stage\":\"fit\",\"why\":%J}", id, no);
        return -1;
    }
    tr.c = c; tr.master = m; tr.stage = T_FATAL; tr.i = 0; tr.second = tr.asked = 0; tr.a = tr.b = 0;
    tr.changed = tr.compared = 0; tr.ngood = c->pt->ngood;
    tr.rng = 0x9E3779B97F4A7C15ull ^ hash(blob, n);
    tr.began = rdtsc();
    snprintf(tr.label, sizeof tr.label, "%s", label);
    c->state = C_TRIAL; c->tries++; c->source = source;
    int k = c->tries - 1 < 7 ? c->tries - 1 : 7;
    c->fix[k].ok = 0; c->ran = 0;
    snprintf(c->fix[k].why, sizeof c->fix[k].why, "%s", label);
    say(K_WHITE, "%s, fix %d: %s", c->pt->name, c->tries, label);
    return 0;
}

// 1 answered, -1 crashed or hung, 0 not finished
static int go(life_t *l, uint32_t limit) {
    if (l->idle) return 1;
    if (l->fault) return -1;
    int r = life_run(l, 3);
    if (r == W_IDLE) return 1;
    if (r == W_FAULT) return -1;
    if (l->ticks > limit) { l->fault = F_HANG; return -1; }
    return 0;
}

static int same(life_t *a, life_t *b) { return a->rep_len == b->rep_len && !memcmp(a->rep, b->rep, a->rep_len); }

static int plain(const char *b, uint32_t n) {
    while (n--) if (b[n] < 32 || b[n] > 126) return 0;
    return 1;
}

static void next_run(void) {
    // A clone gets three broken requests and a good one before it's thrown away:
    // some damage only shows later.
    if (tr.stage == T_MUTANT && tr.second < 3) {
        life_drop(tr.b); tr.b = 0;
        if (++tr.second < 3) tr.i++;
        return;
    }
    life_drop(tr.a); life_drop(tr.b); tr.a = tr.b = 0; tr.second = 0;
    tr.i++;
}

static void operate(void) {             // it passed everything
    case_t *c = tr.c; patient_t *p = c->pt;
    if (patch_apply(p->live, &tr.rx) != 0) { fail("live", "it doesn't fit the living patient", 0); return; }
    int k = c->tries - 1 < 7 ? c->tries - 1 : 7;
    c->fix[k].ok = 1;
    snprintf(c->fix[k].why, sizeof c->fix[k].why, "survived %d mutations", MUTANTS);
    if (p->npatch < (int)sizeof p->how - 1) p->how[p->npatch] = (char)('0' + c->source);
    p->fixes++; p->npatch++; total_cured++;
    memcpy(p->swaps, tr.rx.fun, sizeof p->swaps); p->nswap = (int)tr.rx.nfun;
    for (int i = 0; i < MAX_CASES; i++) if (cases[i].state == C_WAITING && cases[i].pt == p) cases[i].recheck = 1;
    uint64_t took = ms() - c->opened;
    say(K_LIME, "%s is healed: patched while running, %lu.%lu s after the crash", p->name,
        (unsigned long)(took / 1000), (unsigned long)(took % 1000 / 100));
    wire_json('V', "{\"case\":%d,\"fix\":%d,\"ok\":true,\"good\":%d,\"mutants\":%d,\"changed\":%d,\"compared\":%d,\"source\":%d,"
              "\"trial_us\":%u,\"ms\":%u}", c->id, c->tries, tr.ngood, MUTANTS, tr.changed, tr.compared, c->source, us_since(tr.began), took);
    close_case(c, C_CURED);
    // Whoever sent the deadly request is still waiting.
    p->now = c->req; p->now_id = c->ask_id; p->now_self = 0; p->busy = 2;
    trial_end();
}

static void trial_step(void) {
    uint64_t turn = rdtsc();
    while (tr.c && us_since(turn) < TURN_US) {
        case_t *c = tr.c; patient_t *p = c->pt;
        const req_t *r = tr.stage == T_GOOD ? &p->good[tr.i % HISTORY] : tr.stage == T_MUTANT ? &tr.m : &c->req;

        if (tr.stage == T_GOOD && tr.i >= tr.ngood)     { tr.stage = T_MUTANT; tr.i = 0; continue; }
        if (tr.stage == T_MUTANT && tr.i >= MUTANTS)    { tr.stage = T_LIVE; tr.i = 0; continue; }
        if (tr.stage == T_LIVE && p->busy) return;      // not while it's talking to somebody

        if (tr.a && tr.second && tr.a->idle && !tr.asked) {     // same clone, next request
            if (tr.second < 3 || !tr.ngood) mutate(&tr.m); else tr.m = p->good[rnd((uint32_t)tr.ngood)];
            life_ask(tr.a, tr.m.b, tr.m.len);
            tr.asked = 1;
        }
        if (!tr.a) {
            tr.asked = 1; tr.dirty = 0;
            if (tr.stage == T_MUTANT) mutate(&tr.m);
            tr.a = life_clone(tr.stage == T_LIVE ? p->live : tr.master);
            if (tr.a && tr.stage == T_LIVE && patch_apply(tr.a, &tr.rx) != 0) { fail("live", "it doesn't fit the living patient", 0); return; }
            // the unpatched twin, to compare answers with
            if (tr.stage == T_GOOD || tr.stage == T_MUTANT) tr.b = life_clone(c->before);
            if (!tr.a) { fail("fit", "out of memory", 0); return; }
            life_ask(tr.a, r->b, r->len);
            if (tr.b) life_ask(tr.b, r->b, r->len);
        }
        int x = go(tr.a, HANG_MS);
        if (!x) return;
        if (x < 0) {
            char why_[72];
            const char *f = fault_name(tr.a->fault);
            if (tr.stage == T_FATAL)     snprintf(why_, sizeof why_, "same request, still %s", f);
            else if (tr.stage == T_GOOD) snprintf(why_, sizeof why_, "a good request now %s", f);
            else if (tr.stage == T_LIVE) snprintf(why_, sizeof why_, "fails on the living patient");
            else                         snprintf(why_, sizeof why_, "mutation %d %s", tr.i + 1, f);
            static const char *const st[] = { "fatal", "good", "mutant", "live" };
            fail(st[tr.stage], why_, r);
            return;
        }
        if (!plain(r->b, r->len)) tr.dirty = 1;
        if (!tr.dirty && !plain(tr.a->rep, tr.a->rep_len)) {
            fail(tr.stage == T_FATAL ? "fatal" : tr.stage == T_GOOD ? "good" : "mutant", "raw memory leaks into its answer", r);
            return;
        }
        if (tr.stage == T_FATAL || tr.stage == T_LIVE) {
            if (!tr.a->rep_len) { fail("fatal", "it survives, but says nothing", r); return; }
            if (tr.stage == T_LIVE) { operate(); return; }
            next_run(); tr.i = 0; tr.asked = 0; tr.stage = T_GOOD;
            continue;
        }
        if (tr.b) {
            int y = go(tr.b, tr.stage == T_GOOD ? HANG_MS : 6);     // its twin may well hang
            if (!y) return;
            if (y > 0) {
                tr.compared++;
                if (!same(tr.a, tr.b)) {
                    if (tr.stage == T_GOOD) { fail("good", "a good request gets a different answer", r); return; }
                    tr.changed++;
                }
            }
        }
        if (tr.stage == T_MUTANT) c->ran = tr.i + 1;
        tr.asked = 0;
        next_run();
    }
}

// ---- one turn of everything
int cases_step(void) {
    int busy = 0;
    uint64_t t = ms();
    for (int i = 0; i < MAX_PATIENTS; i++) {
        patient_t *p = &patients[i];
        if (!p->used) continue;
        if (!p->busy)
            for (int k = 0; k < 16; k++)
                if (queue[k].used && queue[k].p == p) {
                    p->now = queue[k].r; p->now_id = queue[k].id; p->now_self = 0;
                    queue[k].used = 0; p->busy = 2;
                    break;
                }
        if (!p->busy && p->nsample && t >= p->next_beat) {
            req_t *s = &p->sample[p->next_sample++ % p->nsample];
            patient_ask(p, s->b, s->len, 0, 1);
            p->next_beat = t + 900 + hash(&(uint64_t[]){ t, (uint64_t)i }, 16) % 700;
        }
        if (p->busy == 2) start(p);
        if (p->busy != 1) continue;
        busy = 1;
        int r = life_run(p->live, 4);
        if (r == W_IDLE) done(p);
        else if (r == W_FAULT) crash(p);
        else if (p->live->ticks > HANG_MS) { p->live->fault = F_HANG; fault_tsc = rdtsc(); crash(p); }
    }
    t = ms();
    for (int i = 0; i < MAX_CASES; i++) {
        case_t *c = &cases[i];
        if (c->state != C_WAITING) continue;
        uint64_t age = t - c->opened;
        // Every patient's chart goes out at once. The surgeon has more heads than we have tables.
        if (brain_linked && !c->sent && !c->recheck && c == oldest(c->pt)) send_chart(c);
        if (tr.c) continue;
        if (c->recheck) {
            c->recheck = 0;
            life_t *l = life_clone(c->pt->live);
            int r = -1;
            if (l) { life_ask(l, c->req.b, c->req.len); while (!(r = go(l, HANG_MS))) { } }
            int cured = r > 0 && l->rep_len;
            life_drop(l);
            if (cured) {
                close_case(c, C_CURED); total_cured++;
                say(K_LIME, "case %d was the same bug, already fixed", c->id);
                patient_ask(c->pt, c->req.b, c->req.len, c->ask_id, 0);
                continue;
            }
        }
        if (c->hopeless) { const char *w = c->hopeless; c->hopeless = 0; case_last_resort(c, w); }
        else if (age > CASE_LIMIT) case_last_resort(c, "it took too long");
        else if (!brain_linked && age > (net_hope && net_hope() ? 20000 : NO_SURGEON)) case_last_resort(c, "nobody's on the line");
    }
    if (tr.c) { trial_step(); busy = 1; }
    return busy;
}

int trial_view(int *i, int *of) {
    if (!tr.c) return -1;
    *i = tr.i; *of = tr.stage == T_GOOD ? tr.ngood : tr.stage == T_MUTANT ? MUTANTS : 1;
    return tr.stage;
}

// Kill everybody, over and over, and count the pages afterwards.
void stress(int rounds) {
    uint64_t clone_us = 0, over_us = 0, before = pages_free();
    uint32_t kills = 0, healed = 0, wrong = 0, clones = 0;
    for (int n = 0; n < rounds; n++)
        for (int i = 0; i < MAX_PATIENTS; i++) {
            patient_t *p = &patients[i];
            if (!p->used || !p->lethal.len || p->busy) continue;
            uint64_t t = rdtsc();
            life_t *spare = life_clone(p->live);
            clone_us += us_since(t); clones++;
            if (!spare) { wrong++; continue; }
            life_ask(p->live, p->lethal.b, p->lethal.len);
            int r;
            while ((r = life_run(p->live, 4)) == W_SLICE && p->live->ticks < 8) { }
            if (r == W_IDLE) { if (p->fixes) healed++; else wrong++; } else kills++;
            t = rdtsc();
            life_t *body = p->live;
            p->live = life_clone(spare);
            over_us += us_since(t);
            life_drop(body); life_drop(spare);
            life_t *probe = life_clone(p->live);        // still there?
            if (!probe) { wrong++; continue; }
            life_ask(probe, p->sample[0].b, p->sample[0].len);
            while ((r = life_run(probe, 4)) == W_SLICE && probe->ticks < HANG_MS) { }
            if (r != W_IDLE || !probe->rep_len) wrong++;
            life_drop(probe);
        }
    long lost = (long)before - (long)pages_free();
    say(wrong || lost ? K_RED : K_LIME, "stress: %u deaths, %u survived thanks to a fix, %u wrong, %ld pages lost, clone %lu us, takeover %lu us",
        kills, healed, wrong, lost, (unsigned long)(clones ? clone_us / clones : 0), (unsigned long)(clones ? over_us / clones : 0));
}

void chart_print(case_t *c) {
    life_t *b = c->body; struct registers *r = &b->regs;
    say(K_WHITE, "case %d: %s, %s", c->id, c->pt->name, c->title);
    say(K_GREY, "  request   %s", c->req.b);
    if (b->words[0]) say(K_GREY, "  words     %s", b->words);
    if (b->fault == 14) say(K_GREY, "  tried to  %s 0x%lx", b->fault_err & 2 ? "write" : "read", (unsigned long)b->fault_addr);
    say(K_GREY, "  rip %016lx  rsp %016lx  rbp %016lx", (unsigned long)r->rip, (unsigned long)r->rsp, (unsigned long)r->rbp);
    say(K_GREY, "  rax %016lx  rcx %016lx  rdx %016lx", (unsigned long)r->rax, (unsigned long)r->rcx, (unsigned long)r->rdx);
    say(K_GREY, "  rsi %016lx  rdi %016lx  rbx %016lx", (unsigned long)r->rsi, (unsigned long)r->rdi, (unsigned long)r->rbx);
    uint64_t bt[8]; int n = backtrace(b, bt, 8);
    for (int i = 0; i < n; i++) {
        char at[64]; where(c->pt, c->pt->swaps, c->pt->nswap, bt[i] - !!i, at, sizeof at);
        say(K_GREY, "  #%d  %08lx  %s", i, (unsigned long)bt[i], at);
    }
}
