// BoltMedic: everything the medic's files share.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "interrupts.h"

#define MEDIC_VERSION "0.1"

#define REQ_MAX   1024          // the longest request a patient can get
#define REP_MAX   2048          // and the longest answer it can give
#define MAX_LIVES 64
#define MAX_PATIENTS 9
#define MAX_CASES 8
#define HISTORY   24            // good requests remembered per patient

// ---- pages.c: address spaces that share until somebody writes
void     pages_init(void);
uint64_t pages_free(void);
uint64_t space_new(void);
uint64_t space_clone(uint64_t cr3);
void     space_drop(uint64_t cr3);
int      space_map(uint64_t cr3, uint64_t va, int write, int exec);     // one zeroed page
int      space_unshare(uint64_t cr3, uint64_t va);                      // 1: it was a shared page, try again
int      space_read(uint64_t cr3, uint64_t va, void *dst, uint32_t n);
int      space_write(uint64_t cr3, uint64_t va, const void *src, uint32_t n);
int      space_poke(uint64_t cr3, uint64_t va, const void *src, uint32_t n);  // even into code
uint32_t space_pages(uint64_t cr3);

// ---- life.c: one run of a program, frozen or going
enum { W_SLICE = 1, W_IDLE, W_FAULT };          // why it came back to us
enum { F_DIV = 99, F_SMASH, F_HEAP, F_HANG, F_TALK, F_STACK };  // ways to die the CPU doesn't know about

typedef struct life {
    struct registers regs;
    _Alignas(16) uint8_t fx[512];
    uint64_t cr3, brk0, brk;
    int      used, idle;
    uint32_t ticks;                 // ms spent on this request
    uint64_t want, want_cap;        // where next_request() wants the bytes
    uint32_t rep_len;
    char     rep[REP_MAX];
    int      fault;
    uint64_t fault_addr, fault_err;
    char     words[96];             // last words, if the runtime had any
} life_t;

void     lives_init(void);
int      lives_used(void);
life_t  *life_born(const uint8_t *elf, uint32_t size);
life_t  *life_clone(life_t *l);
void     life_drop(life_t *l);
int      life_run(life_t *l, int slice_ms);
void     life_ask(life_t *l, const char *req, uint32_t len);
const char *fault_name(int fault);
extern uint64_t fault_tsc;

// ---- patch.c: new code into a program that is already running
#define PATCH_MAX   (48 * 1024)
#define PATCH_FUNCS 16
typedef struct {
    uint64_t base;                          // where it was linked to live
    uint32_t code_len, data_off, data_len;  // code, then writable data
    uint32_t nfun;
    struct swap { uint64_t from, to; } fun[PATCH_FUNCS];
    uint8_t  bytes[PATCH_MAX];
} patch_t;
int patch_parse(patch_t *p, const uint8_t *b, uint32_t n);
int patch_apply(life_t *l, const patch_t *p);

// ---- cases.c: patients, crashes and the trials
typedef struct { uint16_t len; char b[REQ_MAX]; } req_t;

typedef struct {
    int      used, builtin;
    char     name[16];
    const uint8_t *elf; uint32_t elf_len;
    life_t  *live, *spare;
    int      busy;                  // answering something right now
    req_t    now;
    uint32_t now_id;                // who asked (0: nobody outside)
    int      now_self;              // we asked, to hear its heart
    uint32_t served, crashes, fixes, refused;
    int      in_surgery;
    int      nsample, next_sample;
    req_t    sample[8], lethal;
    req_t    good[HISTORY]; int ngood, good_at;
    uint32_t bad_hash[16]; int nbad;
    uint64_t next_beat, own;        // own: where its code starts, after the runtime
    uint8_t  ekg[40]; uint8_t ekg_q[32]; int ekg_n;
    uint64_t takeover_us;
    int      npatch;
    char     how[12];               // who made each of them, 1 the surgeon and 2 the pharmacy
    struct swap swaps[PATCH_FUNCS]; int nswap;      // what the newest patch replaced
} patient_t;

enum { C_FREE, C_WAITING, C_TRIAL, C_CURED, C_LOST };
typedef struct {
    int      state, id;
    patient_t *pt;
    life_t  *before, *body;         // just before the request, and what it left behind
    req_t    req;
    uint32_t ask_id;
    uint64_t opened, closed;
    int      tries, sent, source;   // source: 1 brain, 2 pharmacy
    int      dosed, recheck;        // had its pharmacy try; somebody else's fix may cover it
    const char *hopeless;               // the surgeon gave up while the table was taken
    char     title[96];
    struct { int ok; char why[72]; } fix[8];
    int      ran;                   // mutated requests survived
} case_t;

extern patient_t patients[MAX_PATIENTS];
extern case_t    cases[MAX_CASES];
extern uint32_t  total_crashes, total_served, total_cured;
extern int       brain_linked;      // 1: yes, 2: yes and lock the pharmacy

void       cases_init(void);
patient_t *patient_find(const char *name);
patient_t *patient_admit(const char *name, const uint8_t *elf, uint32_t len, int builtin);
int        patient_ask(patient_t *p, const char *req, uint32_t len, uint32_t id, int self);
int        cases_step(void);        // 1 if there was something to do
case_t    *case_find(int id);
case_t    *case_on_table(void);     // being tried, or else the one that waits longest
int        case_try(int id, const uint8_t *blob, uint32_t n, const char *label, int source);
void       case_give_up(case_t *c, const char *why);
void       case_last_resort(case_t *c, const char *why);   // the pharmacy, then giving up
void       chart_print(case_t *c);
int        trial_view(int *i, int *of);     // stage 0..3, or -1
void       stress(int rounds);

// ---- wire.c: the line to the ward
void wire_init(void);
int  wire_up(void);                 // somebody's on the other end
void wire_poll(void);
void wire_send(char type, const void *b, uint32_t n);
void wire_json(char type, const char *fmt, ...);        // %J escapes a string, %B bytes (ptr, len)

// ---- the screen: 128 x 48 cells, on the monitor and down the wire
#define COLS 128
#define ROWS 48
enum { K_BLACK, K_DIM, K_GREEN, K_LIME, K_WHITE, K_GREY, K_AMBER, K_RED,
       K_CYAN, K_BLUE, K_PINK, K_DARK, K_MOSS, K_GOLD, K_ROSE, K_SKY };
#define ATTR(fg, bg) ((uint8_t)((bg) << 4 | (fg)))
enum { G_H = 0x80, G_V, G_TL, G_TR, G_BL, G_BR, G_LT, G_RT, G_TT, G_BT, G_X,
       G_FULL, G_MID, G_LIGHT, G_HEAVY, G_LOW, G_HIGH, G_HEART, G_BOLT, G_OK, G_NO,
       G_DOT, G_ARROW, G_SKULL, G_CROSS,
       G_EKG = 0xA0,            // flat, P, up, down, T, shiver, dead
       G_RAIN = 0xB0,           // 32 of them
       G_LOGO = 0xD0 };         // / \ _ | ( ) - , at twice the size, in quarters
#define NRAIN 32
extern uint8_t  font[256][16];
extern uint32_t palette[16];
void font_init(void);
void scr_init(void);
void scr_put(int x, int y, uint8_t ch, uint8_t attr);
int  scr_text(int x, int y, uint8_t attr, const char *fmt, ...);
void scr_fill(int x, int y, int w, int h, uint8_t ch, uint8_t attr);
void scr_show(void);
void scr_where(uint64_t *cells, uint64_t *fnt, uint64_t *pal);  // for a ward that reads our memory
extern int scr_blind;             // nobody's looking at the monitor

void intro(void);
void rain(int ms);

// ---- tui.c and shell.c
void tui_init(void);
void tui_frame(void);
void tui_key(int c);
void say(uint8_t colour, const char *fmt, ...);
void log_clear(void);
void shell_line(char *line);
void tui_secret(const char *what, void (*done)(const char *));   // the next line is nobody's business
void ekg_beat(patient_t *p, int crashed);

uint32_t hash(const void *b, uint32_t n);

// ---- net/: only there in the build for real PCs
#define MAYBE __attribute__((weak))
struct bootinfo;
MAYBE void pc_clock(struct bootinfo *bi);
MAYBE void net_start(void);
MAYBE void net_step(void);
MAYBE int  net_shell(const char *cmd, char *rest);
MAYBE int  net_hope(void);                  // somebody may pick up any moment
MAYBE const char *net_note(void);
MAYBE int  line_up(void);                   // 0, or which call this is
MAYBE int  line_get(void);
MAYBE void line_put(const void *b, uint32_t n);

// ---- clock.c
void     clock_poll(void);
int      clock_good(void);
uint64_t clock_hz(void);
uint64_t ms(void);
uint64_t us_since(uint64_t tsc);
