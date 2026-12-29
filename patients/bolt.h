// What a patient can use. Write setup() if you need one, and request().
#pragma once
typedef unsigned long size_t;
#define NULL ((void *)0)

void setup(void);                           // once, before the first request
void request(char *line);                   // every request, already 0-terminated

void say(const char *fmt, ...);             // add to the answer: %s %d %c %%
void format(char *out, const char *fmt, ...);

void  *malloc(size_t n);
void   free(void *p);
void  *memcpy(void *d, const void *s, size_t n);
void  *memset(void *d, int c, size_t n);
size_t strlen(const char *s);
char  *strcpy(char *d, const char *s);
char  *strncpy(char *d, const char *s, size_t n);
char  *strcat(char *d, const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strchr(const char *s, int c);
int    atoi(const char *s);
char  *word(char **line);                   // cuts the next word off, "" at the end

// Requests to keep its heart going, and the one that kills it.
#define PULSE(...)  const char *const bolt_pulse[] = { __VA_ARGS__, 0 }
#define LETHAL(s)   const char *const bolt_lethal = s
