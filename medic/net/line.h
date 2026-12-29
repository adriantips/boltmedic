#pragma once
#include <stdint.h>
enum { L_NONET, L_CALLING, L_UP, L_AGAIN, L_CLOSED, L_REST };       // REST: the ward hung up because nothing happens. The next crash calls it again
extern int line_state; extern const char *line_why;
void line_start(void), line_wake(void);
int  line_up(void), line_get(void);
void line_put(const void *b, uint32_t n);
