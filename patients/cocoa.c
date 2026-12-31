// cocoa: splits a pot of hot chocolate fairly.
//   POUR millilitres people     POTS
#include "bolt.h"

static int pots, poured;

PULSE("POUR 900 3", "POUR 1200 5", "POTS", "POUR 250 1", "POUR 700 2");
LETHAL("POUR 900 0");

static int share(int ml, int people) {
    return ml / people;
}

static void pour(int ml, int people) {
    if (ml < 0) { say("You can't pour cocoa back."); return; }
    if (people <= 0) { say("I need at least one person."); return; }
    int each = share(ml, people);
    pots++;
    poured += ml;
    say("%d ml each for %d", each, people);
    if (each > 400) say(", and a tummy ache");
    say(".");
}

void request(char *line) {
    char *cmd = word(&line);
    if (!strcmp(cmd, "POUR"))      { int ml = atoi(word(&line)); pour(ml, atoi(word(&line))); }
    else if (!strcmp(cmd, "POTS")) say("%d pots, %d ml in all.", pots, poured);
    else say("Try POUR or POTS.");
}
