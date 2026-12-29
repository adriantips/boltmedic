#include "bolt.h"
static int asked;
void request(char *line) {
    char *cmd = word(&line);
    asked++;
    if (!strcmp(cmd, "DIV")) { int by = atoi(line); say("%d", 100 / by); }
    else if (!strcmp(cmd, "AT")) { int *p = atoi(line) == 1 ? &asked : NULL; say("%d", *p > 0); }
    else say("asked %d", asked);
}
