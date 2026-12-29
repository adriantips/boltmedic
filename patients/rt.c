// The few functions a patient leans on, and the loop that feeds it requests.
#include "bolt.h"
#include <stdarg.h>

enum { OP_NEXT, OP_REPLY, OP_BRK, OP_LOG, OP_DIE };

static long gate(long op, long a, long b) {
    long r;
    __asm__ volatile("int $0x70" : "=a"(r) : "a"(op), "D"(a), "S"(b) : "memory");
    return r;
}

unsigned long __stack_chk_guard = 0x00B0175A17EA9A00ul;
__attribute__((noreturn)) static void die(long how, const char *words) {
    gate(OP_DIE, how, (long)words);
    for (;;) { }
}
__attribute__((noreturn)) void __stack_chk_fail(void) { die(1, "a stack buffer was written past its end"); }

__attribute__((weak)) void setup(void) { }

static char line[1025];
static void check_heap(void);           // damage gets noticed in the request that did it

__attribute__((noreturn)) void _start(void) {
    setup();
    for (;;) {
        gate(OP_NEXT, (long)line, sizeof line);
        request(line);
        check_heap();
    }
}

// ---- strings
void *memcpy(void *d, const void *s, size_t n) { char *a = d; const char *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, size_t n) { char *a = d; while (n--) *a++ = (char)c; return d; }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
char *strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) { } return r; }
char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}
char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
int atoi(const char *s) {
    unsigned v = 0; int neg = 0;
    while (*s == ' ') s++;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned)(*s++ - '0');
    return (int)(neg ? 0u - v : v);
}
char *word(char **p) {
    char *s = *p;
    while (*s == ' ') s++;
    char *e = s;
    while (*e && *e != ' ') e++;
    *p = *e ? e + 1 : e;
    *e = 0;
    return s;
}

// ---- printing
static void emit(char **out, const char *s, size_t n) {
    if (*out) { memcpy(*out, s, n); *out += n; } else if (n) gate(OP_REPLY, (long)s, (long)n);
}
static void vformat(char *out, const char *f, va_list ap) {
    char t[24];
    for (; *f; f++) {
        const char *s = f; size_t n = 1;
        if (*f == '%' && f[1]) {
            f++;
            if (*f == 's') { s = va_arg(ap, const char *); n = strlen(s); }
            else if (*f == 'c') { t[0] = (char)va_arg(ap, int); s = t; }
            else if (*f == 'd') {
                long v = va_arg(ap, int); int neg = v < 0; char *e = t + sizeof t;
                if (neg) v = -v;
                s = e;
                do *(char *)--s = (char)('0' + v % 10); while (v /= 10);
                if (neg) *(char *)--s = '-';
                n = (size_t)(e - s);
            } else s = f;
        } else while (f[1] && f[1] != '%') { f++; n++; }
        emit(&out, s, n);
    }
    if (out) *out = 0;
}
void say(const char *f, ...)               { va_list ap; va_start(ap, f); vformat(0, f, ap); va_end(ap); }
void format(char *out, const char *f, ...) { va_list ap; va_start(ap, f); vformat(out, f, ap); va_end(ap); }

// ---- heap: first fit, fenced on both sides. New memory is full of 0xAA and
// freed memory of 0xDD, so nobody gets away with reading either.
#define FENCE 0x5AFE5AFEul
typedef struct block { size_t size, used; struct block *next; size_t fence; } block;
static block *heap;

static void check(block *b) {
    if (b->fence != FENCE || *(size_t *)((char *)(b + 1) + b->size) != FENCE)
        die(2, "a heap block was written past its end");
}

static void check_heap(void) { for (block *b = heap; b; b = b->next) check(b); }

void *malloc(size_t n) {
    n = (n + 15) & ~15ul;
    if (n > 1u << 20) return NULL;
    block **p = &heap;
    for (; *p; p = &(*p)->next) {
        check(*p);
        if (!(*p)->used && (*p)->size >= n) { (*p)->used = 1; return memset(*p + 1, 0xAA, (*p)->size); }
    }
    size_t whole = sizeof(block) + n + 16;
    long at = gate(OP_BRK, 0, 0);
    if (gate(OP_BRK, at + (long)whole, 0) != at + (long)whole) return NULL;
    block *b = (block *)at;
    b->size = n; b->used = 1; b->next = NULL; b->fence = FENCE;
    *(size_t *)((char *)(b + 1) + n) = FENCE;
    *p = b;
    return memset(b + 1, 0xAA, n);
}

void free(void *p) {
    if (!p) return;
    block *b = (block *)p - 1;
    check(b);
    if (!b->used) die(2, "the same block was freed twice");
    b->used = 0;
    memset(p, 0xDD, b->size);
}
