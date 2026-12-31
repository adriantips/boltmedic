// letters: keeps the last letter to Santa. The sender says how long it is,
// which is trusting of us.
//   SEND length text...     READ
#include "bolt.h"

static char *letter;
static int   length, received;

PULSE("SEND 11 Dear Santa,", "READ", "SEND 5 Hello", "READ", "SEND 20 I would like a robot");
LETHAL("SEND 4 I have been good all year and I can prove it, ask my sister");

static void keep(int n, const char *text) {
    if (n <= 0 || n > 900) { say("That's no length for a letter."); return; }
    size_t real = strlen(text);
    if ((size_t)n != real) { say("That length does not match the text."); return; }
    char *copy = malloc((size_t)n + 1);
    if (!copy) { say("The mailbag is full."); return; }
    strcpy(copy, text);
    free(letter);
    letter = copy;
    length = n;
    received++;
    say("Letter %d received, %d characters.", received, length);
}

static void read_back(void) {
    if (!letter) { say("No letters yet."); return; }
    say("\"%s\"", letter);
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "SEND"))      { int n = atoi(word(&line)); keep(n, line); }
    else if (!strcmp(cmd, "READ")) read_back();
    else say("Try SEND or READ.");
}
