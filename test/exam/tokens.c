// Swaps two words. SWAP first second
#include "bolt.h"
static char *split(char *s) { char *c = strchr(s, ' '); *c = 0; return c + 1; }
void request(char *line) {
    char *cmd = word(&line);
    if (strcmp(cmd, "SWAP")) { say("Try SWAP."); return; }
    char *second = split(line);
    say("%s %s", second, line);
}
