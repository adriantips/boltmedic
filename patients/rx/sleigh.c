// sleigh: how far to the next roof.
//   ROUTE from to     STOPS
#include "bolt.h"

struct stop { const char *name; int x, y; };
static const struct stop stops[] = {
    { "Northpole", 0, 0 }, { "Oslo", 11, 60 }, { "Berlin", 13, 52 }, { "Paris", 2, 48 },
    { "Tokyo", 139, 35 }, { "Lima", -77, -12 }, { "Austin", -97, 30 }, { "Sydney", 151, -33 },
};
#define NSTOPS (int)(sizeof stops / sizeof *stops)
static int planned;

PULSE("ROUTE Oslo Berlin", "ROUTE Paris Lima", "STOPS", "ROUTE Tokyo Sydney", "ROUTE Austin Austin");
LETHAL("ROUTE Oslo Atlantis");

static const struct stop *find(const char *name) {
    for (int i = 0; i < NSTOPS; i++)
        if (!strcmp(stops[i].name, name)) return &stops[i];
    return NULL;
}

static int away(int a, int b) { return a > b ? a - b : b - a; }

static void route(const char *from, const char *to) {
    const struct stop *a = find(from), *b = find(to);
    if (!a || !b) { say("I don't know the way to %s.", a ? to : from); return; }
    int steps = away(a->x, b->x) + away(a->y, b->y);
    planned++;
    say("%s to %s: %d degrees of sky", a->name, b->name, steps);
    say(steps ? "." : ". You're already there.");
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "ROUTE"))      { char *f = word(&line); route(f, word(&line)); }
    else if (!strcmp(cmd, "STOPS")) say("%d stops known, %d routes planned.", NSTOPS, planned);
    else say("Try ROUTE or STOPS.");
}
