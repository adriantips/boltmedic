// Adds up nested sums: SUM (1(2 3)4)
#include "bolt.h"
static char *at;
static int group(void) {
    int total = 0;
    char digits[64];
    while (*at && *at != ')') {
        if (*at == '(') { at++; total += group(); if (*at == ')') at++; }
        else if (*at >= '0' && *at <= '9') {
            int n = 0;
            while (*at >= '0' && *at <= '9' && n < 63) digits[n++] = *at++;
            digits[n] = 0;
            total += atoi(digits);
        }
        else at++;
    }
    return total;
}
void request(char *line) {
    char *cmd = word(&line);
    if (strcmp(cmd, "SUM")) { say("Try SUM."); return; }
    at = line;
    say("%d", group());
}
