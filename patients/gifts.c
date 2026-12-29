// gifts: wraps presents and swaps the ones nobody wanted.
//   WRAP what     SWAP number what     LOOK number
#include "bolt.h"

#define MAX 64
struct gift { char *what; int swaps; };
static struct gift *pile[MAX];
static int count;

PULSE("WRAP socks", "LOOK 0", "WRAP a-drum-kit", "LOOK 1", "LOOK 99");
LETHAL("SWAP 0 a-pony");

static struct gift *wrap(const char *what) {
    struct gift *g = malloc(sizeof *g);
    if (!g) return NULL;
    g->what = malloc(strlen(what) + 1);
    if (!g->what) { free(g); return NULL; }
    strcpy(g->what, what);
    g->swaps = 0;
    return g;
}

static void swap(int n, const char *what) {
    if (n < 0 || n >= count) { say("No such gift."); return; }
    struct gift *old = pile[n], *fresh = wrap(what);
    if (!fresh) { say("Out of wrapping paper."); return; }
    pile[n] = fresh;
    char old_what[64];
    strcpy(old_what, old->what);
    int old_swaps = old->swaps;
    free(old->what);
    free(old);
    fresh->swaps = old_swaps + 1;
    say("Swapped %s for %s.", old_what, fresh->what);
}

void setup(void) { pile[count++] = wrap("a-jumper"); }

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "WRAP")) {
        if (count == MAX) { say("The tree is full."); return; }
        struct gift *g = wrap(word(&line));
        if (!g) { say("Out of wrapping paper."); return; }
        pile[count] = g;
        say("Gift %d is %s.", count++, g->what);
    }
    else if (!strcmp(cmd, "SWAP")) { int n = atoi(word(&line)); swap(n, word(&line)); }
    else if (!strcmp(cmd, "LOOK")) {
        int n = atoi(word(&line));
        if (n < 0 || n >= count) say("No such gift.");
        else say("Gift %d is %s, swapped %d times.", n, pile[n]->what, pile[n]->swaps);
    }
    else say("Try WRAP, SWAP or LOOK.");
}
